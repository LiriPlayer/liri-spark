// Liri Spark Watch: any video the browser can play -> AVI for the watch (MJPEG + PCM), all in the browser.
// Used by the WebUI (upload) and, written to the card as Video-Umwandler.html, without the watch.
// Works on plain http pages: no WebCodecs, no SharedArrayBuffer, no download from elsewhere.
// Every MCU row of a JPEG is its own restart interval, so both cores of the watch share one picture.
const UhrVideo = (() => {
  "use strict";
  // ---------- worker: baseline JPEG 4:2:0 with one restart interval per MCU row ----------
  function workerMain() {
    const ZZ = [0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63];
    const QY = [16,11,10,16,24,40,51,61,12,12,14,19,26,58,60,55,14,13,16,24,40,57,69,56,14,17,22,29,51,87,80,62,18,22,37,56,68,109,103,77,24,35,55,64,81,104,113,92,49,64,78,87,103,121,120,101,72,92,95,98,112,100,103,99];
    const QC = [17,18,24,47,99,99,99,99,18,21,26,66,99,99,99,99,24,26,56,99,99,99,99,99,47,66,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99];
    const DCY = [[0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0],[0,1,2,3,4,5,6,7,8,9,10,11]];
    const DCC = [[0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0],[0,1,2,3,4,5,6,7,8,9,10,11]];
    const hex = (s) => s.match(/../g).map((h) => parseInt(h, 16));
    const ACY = [[0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d], hex("01020300041105122131410613516107227114328191a1082342b1c11552d1f02433627282090a161718191a25262728292a3435363738393a434445464748494a535455565758595a636465666768696a737475767778797a838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9fa")];
    const ACC = [[0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77], hex("000102031104052131061241510761711322328108144291a1b1c109233352f0156272d10a162434e125f11718191a262728292a35363738393a434445464748494a535455565758595a636465666768696a737475767778797a82838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae2e3e4e5e6e7e8e9eaf2f3f4f5f6f7f8f9fa")];
    const table = ([bits, vals]) => {
      if (bits.reduce((x, y) => x + y) !== vals.length) throw new Error("Codetabelle falsch");
      const code = new Uint16Array(256), len = new Uint8Array(256);
      let c = 0, k = 0;
      for (let l = 1; l <= 16; l++) { for (let i = 0; i < bits[l - 1]; i++) { code[vals[k]] = c++; len[vals[k++]] = l; } c <<= 1; }
      return { code, len };
    };
    const hDY = table(DCY), hDC = table(DCC), hAY = table(ACY), hAC = table(ACC);
    const AAN = [1, 1.387039845, 1.306562965, 1.175875602, 1, 0.785694958, 0.541196100, 0.275899379];
    let out = new Uint8Array(1 << 17), pos = 0, acc = 0, nb = 0;
    const byte = (b) => { if (pos >= out.length) { const n = new Uint8Array(out.length * 2); n.set(out); out = n; } out[pos++] = b; };
    const word = (w) => { byte(w >> 8); byte(w & 255); };
    const bits = (v, n) => {
      acc = (acc << n) | v; nb += n; // at most 7 + 16 bits
      while (nb >= 8) { const b = (acc >> (nb - 8)) & 255; byte(b); if (b === 255) byte(0); nb -= 8; }
      acc &= (1 << nb) - 1;
    };
    const flush = () => { if (nb) bits((1 << (8 - nb)) - 1, 8 - nb); acc = nb = 0; };
    const blk = new Float32Array(64), zz = new Int16Array(64);
    const pass = (d, o, s) => { // AAN forward DCT, one row or column
      const t0 = d[o] + d[o + 7 * s], t7 = d[o] - d[o + 7 * s], t1 = d[o + s] + d[o + 6 * s], t6 = d[o + s] - d[o + 6 * s];
      const t2 = d[o + 2 * s] + d[o + 5 * s], t5 = d[o + 2 * s] - d[o + 5 * s], t3 = d[o + 3 * s] + d[o + 4 * s], t4 = d[o + 3 * s] - d[o + 4 * s];
      const p0 = t0 + t3, p3 = t0 - t3, p1 = t1 + t2, p2 = t1 - t2;
      d[o] = p0 + p1; d[o + 4 * s] = p0 - p1;
      const z1 = (p2 + p3) * 0.707106781;
      d[o + 2 * s] = p3 + z1; d[o + 6 * s] = p3 - z1;
      const q0 = t4 + t5, q1 = t5 + t6, q2 = t6 + t7;
      const z5 = (q0 - q2) * 0.382683433, z2 = 0.541196100 * q0 + z5, z4 = 1.306562965 * q2 + z5, z3 = q1 * 0.707106781;
      const z11 = t7 + z3, z13 = t7 - z3;
      d[o + 5 * s] = z13 + z2; d[o + 3 * s] = z13 - z2; d[o + s] = z11 + z4; d[o + 7 * s] = z11 - z4;
    };
    const coded = (rec, hd, ha, dc) => {
      for (let i = 0; i < 64; i += 8) pass(blk, i, 1);
      for (let i = 0; i < 8; i++) pass(blk, i, 8);
      let last = 0;
      for (let k = 0; k < 64; k++) {
        const v = blk[ZZ[k]] * rec[k], r = (v < 0 ? v - 0.5 : v + 0.5) | 0;
        zz[k] = r;
        if (r) last = k;
      }
      const diff = zz[0] - dc, m = diff < 0 ? -diff : diff, s = 32 - Math.clz32(m);
      bits(hd.code[s], hd.len[s]);
      if (s) bits(diff < 0 ? diff + (1 << s) - 1 : diff, s);
      let run = 0;
      for (let k = 1; k <= last; k++) {
        const v = zz[k];
        if (!v) { run++; continue; }
        while (run > 15) { bits(ha.code[0xF0], ha.len[0xF0]); run -= 16; }
        const a = v < 0 ? -v : v, n = 32 - Math.clz32(a), c = (run << 4) | n;
        bits(ha.code[c], ha.len[c]);
        bits(v < 0 ? v + (1 << n) - 1 : v, n);
        run = 0;
      }
      if (last < 63) bits(ha.code[0], ha.len[0]);
      return zz[0];
    };
    let Y, Cb, Cr, pw = 0, ph = 0;
    const planes = (px, w, h) => {
      const W = (w + 15) & ~15, H = (h + 15) & ~15;
      if (pw !== W || ph !== H) { pw = W; ph = H; Y = new Float32Array(W * H); Cb = new Float32Array(W * H / 4); Cr = new Float32Array(W * H / 4); }
      Cb.fill(0); Cr.fill(0);
      for (let y = 0; y < H; y++) {
        const sy = y < h ? y : h - 1, cy = (y >> 1) * (W >> 1);
        for (let x = 0; x < W; x++) {
          const i = (sy * w + (x < w ? x : w - 1)) * 4, r = px[i], g = px[i + 1], b = px[i + 2], c = cy + (x >> 1);
          Y[y * W + x] = 0.299 * r + 0.587 * g + 0.114 * b - 128;
          Cb[c] += (-0.168736 * r - 0.331264 * g + 0.5 * b) * 0.25;
          Cr[c] += (0.5 * r - 0.418688 * g - 0.081312 * b) * 0.25;
        }
      }
    };
    const load = (p, stride, x, y) => { for (let r = 0, k = 0; r < 8; r++) { let o = (y + r) * stride + x; for (let c = 0; c < 8; c++) blk[k++] = p[o++]; } };
    const encode = (w, h, q) => {
      const f = q < 50 ? 5000 / q : 200 - 2 * q;
      const scale = (t) => { const z = new Uint8Array(64), rec = new Float32Array(64); for (let k = 0; k < 64; k++) { const n = ZZ[k], v = Math.max(1, Math.min(255, Math.floor((t[n] * f + 50) / 100))); z[k] = v; rec[k] = 1 / (v * AAN[n >> 3] * AAN[n & 7] * 8); } return { z, rec }; };
      const a = scale(QY), b = scale(QC), mw = pw >> 4, mh = ph >> 4;
      pos = acc = nb = 0;
      word(0xFFD8);
      word(0xFFE0); word(16); [0x4A, 0x46, 0x49, 0x46, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0].forEach(byte);
      [a, b].forEach((t, i) => { word(0xFFDB); word(67); byte(i); t.z.forEach(byte); });
      word(0xFFC0); word(17); byte(8); word(h); word(w); byte(3); [1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1].forEach(byte);
      word(0xFFC4); word(2 + 4 * 17 + DCY[1].length + ACY[1].length + DCC[1].length + ACC[1].length);
      [[0x00, DCY], [0x10, ACY], [0x01, DCC], [0x11, ACC]].forEach(([id, t]) => { byte(id); t[0].forEach(byte); t[1].forEach(byte); });
      word(0xFFDD); word(4); word(mw);
      word(0xFFDA); word(12); byte(3); [1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0].forEach(byte);
      for (let my = 0; my < mh; my++) {
        if (my) word(0xFFD0 + ((my - 1) & 7));
        let dy = 0, db = 0, dr = 0;
        for (let mx = 0; mx < mw; mx++) {
          const x = mx * 16, y = my * 16;
          load(Y, pw, x, y); dy = coded(a.rec, hDY, hAY, dy);
          load(Y, pw, x + 8, y); dy = coded(a.rec, hDY, hAY, dy);
          load(Y, pw, x, y + 8); dy = coded(a.rec, hDY, hAY, dy);
          load(Y, pw, x + 8, y + 8); dy = coded(a.rec, hDY, hAY, dy);
          load(Cb, pw >> 1, mx * 8, my * 8); db = coded(b.rec, hDC, hAC, db);
          load(Cr, pw >> 1, mx * 8, my * 8); dr = coded(b.rec, hDC, hAC, dr);
        }
        flush();
      }
      word(0xFFD9);
      return pos;
    };
    let q = 72;
    onmessage = (e) => {
      const { k, px, w, h, want, most } = e.data;
      planes(new Uint8ClampedArray(px), w, h);
      let n = encode(w, h, Math.round(q));
      for (let i = 0; i < 4 && n > most && q > 14; i++) { q = Math.max(14, q * Math.max(0.6, Math.sqrt(want / n))); n = encode(w, h, Math.round(q)); }
      const res = out.slice(0, n).buffer, used = Math.round(q);
      q = Math.max(14, Math.min(82, q + Math.max(-6, Math.min(3, (want / n - 1) * 10)))); // next picture of this worker
      postMessage({ k, jpg: res, px, q: used }, [res, px]);
    };
  }

  // ---------- AVI: one RIFF, idx1, sound in front of the pictures it belongs to ----------
  function aviWriter(w, h, us, rate) {
    let parts = [], bytes = 0, pending = 0, blobs = [];
    const idx = [], str = (s) => Uint8Array.from(s, (c) => c.charCodeAt(0));
    let movi = 4, frames = 0, samples = 0, biggest = 0;
    const add = (id, data) => {
      const head = new Uint8Array(8);
      head.set(str(id)); new DataView(head.buffer).setUint32(4, data.length, true);
      parts.push(head, data);
      if (data.length & 1) parts.push(new Uint8Array(1));
      idx.push(id, movi, data.length);
      const n = 8 + data.length + (data.length & 1);
      movi += n; bytes += n; pending += n;
      biggest = Math.max(biggest, data.length);
      if (pending > 3e7) { blobs.push(new Blob(parts)); parts = []; pending = 0; } // big blobs live on the disk
    };
    return {
      get bytes() { return bytes; },
      get frames() { return frames; },
      frame(d) { add("00dc", d); frames++; }, // empty = same picture again
      sound(pcm) { add("01wb", new Uint8Array(pcm.buffer, pcm.byteOffset, pcm.byteLength)); samples += pcm.length; },
      finish() {
        const chunk = (id, ...data) => { const n = data.reduce((a, d) => a + d.length, 0), o = new Uint8Array(8 + n); o.set(str(id)); new DataView(o.buffer).setUint32(4, n, true); let p = 8; for (const d of data) { o.set(d, p); p += d.length; } return o; };
        const u32 = (...v) => new Uint8Array(new Uint32Array(v).buffer), u16 = (...v) => new Uint8Array(new Uint16Array(v).buffer);
        const video = chunk("LIST", str("strl"),
          chunk("strh", str("vidsMJPG"), u32(0, 0, 0, us, 1000000, 0, frames, biggest, 0xFFFFFFFF, 0), u16(0, 0, w, h)),
          chunk("strf", u32(40, w, h), u16(1, 24), str("MJPG"), u32(w * h * 3, 0, 0, 0, 0)));
        const audio = rate ? [chunk("LIST", str("strl"),
          chunk("strh", str("auds"), u32(0, 0, 0, 0, 1, rate, 0, samples, rate, 0xFFFFFFFF, 2), u16(0, 0, 0, 0)),
          chunk("strf", u16(1, 1), u32(rate, rate * 2), u16(2, 16)))] : [];
        const hdrl = chunk("LIST", str("hdrl"), chunk("avih", u32(us, Math.round(bytes / Math.max(1, frames) * 1e6 / us), 0, 0x110, frames, 0, rate ? 2 : 1, biggest, w, h, 0, 0, 0, 0)), video, ...audio);
        const index = new Uint8Array(8 + idx.length / 3 * 16), iv = new DataView(index.buffer);
        index.set(str("idx1")); iv.setUint32(4, index.length - 8, true);
        for (let i = 0, p = 8; i < idx.length; i += 3, p += 16) { index.set(str(idx[i]), p); iv.setUint32(p + 4, 0x10, true); iv.setUint32(p + 8, idx[i + 1], true); iv.setUint32(p + 12, idx[i + 2], true); }
        const riff = new Uint8Array(12), rv = new DataView(riff.buffer);
        riff.set(str("RIFF")); rv.setUint32(4, 4 + hdrl.length + 12 + bytes + index.length, true); riff.set(str("AVI "), 8);
        const list = new Uint8Array(12), lv = new DataView(list.buffer);
        list.set(str("LIST")); lv.setUint32(4, 4 + bytes, true); list.set(str("movi"), 8);
        return new Blob([riff, hdrl, list, ...blobs, ...parts, index], { type: "video/avi" });
      },
    };
  }

  // ---------- sound: 22 kHz mono, 16 bit ----------
  const RATE = 22050;
  function toPcm(buf) { // AudioBuffer -> Int16Array, quiet tracks up to 3x louder (small speaker)
    const n = buf.length, ch = [];
    for (let c = 0; c < buf.numberOfChannels; c++) ch.push(buf.getChannelData(c));
    const l = ch[0], r = ch.length > 1 ? ch[1] : ch[0], pcm = new Int16Array(n);
    let top = 0;
    for (let i = 0; i < n; i++) { const v = Math.abs(l[i] + r[i]) / 2; if (v > top) top = v; }
    const g = top > 0 ? Math.min(3, 0.95 / top) * 32767 / 2 : 0;
    for (let i = 0; i < n; i++) pcm[i] = (l[i] + r[i]) * g;
    return pcm;
  }
  async function soundOf(file) {
    const Ctx = window.OfflineAudioContext || window.webkitOfflineAudioContext;
    if (!Ctx) return null;
    try { return toPcm(await new Ctx(1, 1, RATE).decodeAudioData(await file.arrayBuffer())); }
    catch (e) { return null; } // no track
  }
  const once = (el, ok, ms) => new Promise((res, rej) => {
    const t = ms && setTimeout(() => rej(new Error("Video reagiert nicht")), ms);
    const end = (f) => (e) => { clearTimeout(t); el.removeEventListener(ok, a); el.removeEventListener("error", b); f(e); };
    const a = end(res), b = end(() => rej(new Error("Dieses Videoformat kann dein Browser nicht abspielen")));
    el.addEventListener(ok, a); el.addEventListener("error", b);
  });
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  // ---------- pictures: the browser plays the file as fast as nothing is lost ----------
  // opt: progress(share 0..1, text), wide (landscape 502 px for the watch held sideways), signal
  async function convert(file, opt = {}) {
    const say = opt.progress || (() => {});
    const v = document.createElement("video"), v2 = document.createElement("video"); // v2 fetches single pictures
    if (!v.requestVideoFrameCallback) throw new Error("Browser zu alt: bitte Chrome, Edge, Safari oder Firefox aktualisieren");
    const url = URL.createObjectURL(file);
    for (const e of [v, v2]) {
      e.muted = true; e.playsInline = true; e.preload = "auto";
      e.style.cssText = "position:fixed;right:0;bottom:0;width:2px;height:2px;opacity:.01;pointer-events:none"; // has to be in the page to be played
    }
    const workers = [];
    let hidden = null;
    try {
      say(0, "Video öffnen");
      const ready = once(v, "loadeddata", 60000);
      v.src = url; document.body.appendChild(v);
      await ready;
      const sw = v.videoWidth, sh = v.videoHeight, dur = v.duration;
      if (!sw || !sh) throw new Error("Datei enthält kein Bild");
      if (!isFinite(dur) || dur <= 0) throw new Error("Länge des Videos unbekannt");
      // landscape: the watch held sideways enlarges to 502 px, only 360 x 240 leaves time for 24 pictures/s (4:3 becomes 320 x 240; measured 26./27.12.2026)
      const land = sw > sh, small = land && !opt.wide, bw = small ? 360 : land ? 502 : 410, bh = small ? 240 : land ? 410 : 502;
      const s = Math.min(bw / sw, bh / sh), w = Math.max(16, Math.round(sw * s / 2) * 2), h = Math.max(16, Math.round(sh * s / 2) * 2);
      say(0, "Ton lesen");
      // long films: the decoded track would not fit into memory, it is recorded while the film plays once
      const live = dur > 3000 || file.size > 1.6e9;
      let pcm = live ? null : await soundOf(file), rec = null;
      const cv = document.createElement("canvas"); cv.width = w; cv.height = h;
      const pen = (c) => { const x = c.getContext("2d", { alpha: false, willReadFrequently: true }); x.imageSmoothingEnabled = true; x.imageSmoothingQuality = "high"; return x; };
      const cx = pen(cv);

      // frame rate of the file: smallest usual distance of the first pictures
      const seen = [];
      const look = (n, m) => { seen.push(m.mediaTime); if (seen.length < 40) v.requestVideoFrameCallback(look); };
      v.requestVideoFrameCallback(look); v.playbackRate = 0.5;
      await v.play();
      for (let i = 0; i < 60 && seen.length < 24 && !v.ended; i++) await sleep(50);
      v.pause(); seen.length = Math.min(seen.length, 40);
      const gaps = seen.slice(1).map((t, i) => t - seen[i]).filter((d) => d > 0.002).sort((a, b) => a - b);
      const step = gaps.length ? gaps[gaps.length >> 2] : 1 / 24, src = Math.max(1, Math.min(120, 1 / step));
      const top = small || w * h > 130000 ? 24 : 30; // what the watch shows without loss (measured 25.12.2026)
      let fps = src;
      if (fps > top + 1.5) fps = Math.abs(src / 2 - Math.round(src / 2)) < 0.2 && src / 2 >= 20 && src / 2 <= top + 1.5 ? src / 2 : 24;
      if (Math.abs(fps - Math.round(fps)) < 0.06) fps = Math.round(fps);
      const us = Math.round(1e6 / fps), total = Math.max(1, Math.round(dur * 1e6 / us));
      // average / largest picture: decode time and card speed of the watch; whole file below 2 GB
      const room = Math.max(4000, 1.9e9 / total - RATE * 2 * us / 1e6);
      const want = Math.min(small ? 12000 : w * h > 130000 ? 18500 : 17000, room), most = Math.min(small ? 17000 : w * h > 130000 ? 24000 : 25000, room * 1.4);

      const code = URL.createObjectURL(new Blob(["(" + workerMain + ")()"], { type: "text/javascript" }));
      const avi = [null], done = new Map(), free = [];
      let sent = 0, back = 0, written = 0, soundAt = 0, failed = null, qSum = 0;
      const BLOCK = 8; // pictures per sound chunk
      const flush = (all) => {
        const track = pcm || rec;
        if (!avi[0]) avi[0] = aviWriter(w, h, us, track ? RATE : 0);
        while (done.has(written)) {
          if (track && written % BLOCK === 0) {
            const to = Math.min(track.length, Math.round((written + BLOCK) * us / 1e6 * RATE));
            if (rec && !all && rec.length < Math.round((written + BLOCK) * us / 1e6 * RATE)) break; // still being recorded
            if (to > soundAt) { avi[0].sound(track.slice(soundAt, to)); soundAt = to; }
          }
          avi[0].frame(done.get(written)); done.delete(written); written++;
        }
      };
      const count = Math.max(2, Math.min(8, (navigator.hardwareConcurrency || 4) - 1));
      for (let i = 0; i < count; i++) {
        const k = new Worker(code); k.busy = 0;
        k.onmessage = (e) => { k.busy--; back++; qSum += e.data.q; free.push(e.data.px); done.set(e.data.k, new Uint8Array(e.data.jpg)); try { flush(false); } catch (x) { failed = x; } };
        k.onerror = (e) => { failed = new Error("Umwandlung: " + (e.message || "Helfer gestoppt")); };
        workers.push(k);
      }
      const NONE = new Uint8Array(0);
      let k = 0, img = null, used = false;
      const encode = (n, px) => {
        const wk = workers.reduce((a, b) => (b.busy < a.busy ? b : a));
        wk.busy++; sent++;
        wk.postMessage({ k: n, px, w, h, want, most }, [px]);
      };
      const emit = () => { // picture `img` is on the screen at time k
        if (used) done.set(k, NONE);
        else { used = true; encode(k, img); }
        k++;
      };
      // ----- live sound of long films
      let ctx = null;
      if (live) {
        ctx = new (window.AudioContext || window.webkitAudioContext)({ sampleRate: RATE });
        const node = ctx.createMediaElementSource(v), tap = ctx.createScriptProcessor(4096, 2, 1);
        const list = []; let n = 0;
        rec = { get length() { return n; }, slice(a, b) { const o = new Int16Array(b - a); let p = 0; for (const c of list) { const x = Math.max(a, p), y = Math.min(b, p + c.length); if (x < y) o.set(c.subarray(x - p, y - p), x - a); p += c.length; if (p >= b) break; } return o; } };
        tap.onaudioprocess = (e) => { if (v.paused || v.seeking || v.ended) return; const l = e.inputBuffer.getChannelData(0), r = e.inputBuffer.getChannelData(1), o = new Int16Array(l.length); for (let i = 0; i < o.length; i++) o[i] = Math.max(-1, Math.min(1, l[i] + r[i])) * 16383; list.push(o); n += o.length; };
        node.connect(tap); tap.connect(ctx.destination); v.muted = false; await ctx.resume();
      }
      // ----- run
      hidden = () => { if (document.hidden) v.pause(); };
      document.addEventListener("visibilitychange", hidden);
      const seek = async (e, t) => { const p = once(e, "seeked", 20000); e.currentTime = t; await p; };
      await seek(v, 0);
      // the browser shows at most one picture per refresh of the screen: faster playing only loses pictures
      const hz = await new Promise((res) => { let n = 0, a = 0; const f = (t) => { if (!n++) a = t; if (n > 20) res(Math.max(30, Math.min(240, 20000 / (t - a)))); else requestAnimationFrame(f); }; requestAnimationFrame(f); setTimeout(() => res(60), 3000); });
      const most1 = Math.max(0.5, Math.min(8, 0.85 * hz / (src < 45 ? src : fps * 1.2)));
      const tol = Math.max(step * 0.95, us * 0.6e-6); // fast sources: the neighbour picture is good enough
      let last = -1, rate = live ? 1 : most1 * 0.8, lost = 0, tick = performance.now(), moved = tick;
      const t0 = performance.now(), eps = us / 4e6;
      // Time stamp of the picture on the screen. The time a frame callback reports can already be one picture
      // behind what drawImage() paints; the VideoFrame of the element knows better (also without https).
      const stamp = (e) => { let f; try { f = new VideoFrame(e); return f.timestamp / 1e6; } catch (x) { return NaN; } finally { if (f) f.close(); } };
      const exact = typeof VideoFrame === "function" && !isNaN(stamp(v));
      const grab = (e, x, reported) => {
        let t = reported;
        for (let i = 0; i < 4; i++) {
          const a = exact ? stamp(e) : reported;
          x.drawImage(e, 0, 0, w, h);
          t = exact ? stamp(e) : reported;
          if (a === t) break;
        }
        return t;
      };
      const keep = (t) => { img = cx.getImageData(0, 0, w, h).data.buffer; used = false; last = t; moved = performance.now(); };
      const at = () => k * us / 1e6;
      // pictures the player dropped are fetched one by one from the second element, the first one plays on
      const holes = [];
      let fetching = null;
      const fetchHoles = async () => {
        if (!v2.src) { const p = once(v2, "loadeddata", 60000); v2.src = url; document.body.appendChild(v2); await p; }
        const c2 = document.createElement("canvas"); c2.width = w; c2.height = h;
        const x2 = pen(c2);
        while (holes.length) {
          const n = holes[0], t = n * us / 1e6;
          await seek(v2, Math.min(dur, t + step * 0.3));
          let g = grab(v2, x2, t);
          for (let i = 0; i < 5 && exact && t - g > tol; i++) { await sleep(20); g = grab(v2, x2, t); } // still the old picture
          encode(n, x2.getImageData(0, 0, w, h).data.buffer);
          holes.shift(); moved = performance.now();
        }
      };
      const hole = () => { // picture k is missing
        lost++; holes.push(k++);
        if (!fetching) fetching = fetchHoles().catch((x) => { failed = x; }).then(() => { fetching = null; });
      };
      const onFrame = (now, m) => {
        if (failed) return;
        v.requestVideoFrameCallback(onFrame);
        try {
          const t = grab(v, cx, m.mediaTime);
          if (t <= last + 1e-4) return;
          while (img && k < total && at() < t - eps) { if (!live && at() - last > tol) hole(); else emit(); }
          keep(t);
        } catch (x) { failed = x; }
      };
      const first = grab(v, cx, 0); // the picture at 0 is already there after the seek
      keep(isNaN(first) ? 0 : first);
      v.requestVideoFrameCallback(onFrame);
      v.playbackRate = rate;
      await v.play();
      let lostAt = 0;
      while (!v.ended) {
        await sleep(40);
        if (failed) throw failed;
        if (opt.signal && opt.signal.aborted) throw new Error("Abgebrochen");
        const queue = sent - back;
        if (document.hidden) { say(k / total, "Pause: dieses Fenster muss sichtbar bleiben"); moved = performance.now(); continue; }
        if (!live && (queue > count * 6 || holes.length > 40)) { if (!v.paused) v.pause(); }
        else if (v.paused && !v.ended) { v.playbackRate = rate; await v.play().catch(() => {}); }
        const now = performance.now();
        if (!live && now - tick > 500) { // slower while the second element cannot keep up
          tick = now;
          if (holes.length > 12 && lost > lostAt) rate = Math.max(0.5, rate * 0.85);
          else if (holes.length < 4 && queue < count * 2) rate = Math.min(most1, rate * 1.1);
          lostAt = lost; v.playbackRate = rate;
        }
        if (now - moved > 15000) throw new Error("Video bleibt bei " + Math.round(last) + " s stehen");
        const left = (now - t0) / 1000 / Math.max(0.01, k / total) * (1 - k / total);
        say(Math.min(0.995, k / total), "Umwandeln" + (k > 30 ? ", noch " + (left > 90 ? Math.ceil(left / 60) + " min" : Math.ceil(left) + " s") : ""));
      }
      while (img && k < total) { if (!live && at() - last > tol && at() < dur - step) hole(); else emit(); }
      while (fetching) { if (failed) throw failed; await sleep(20); }
      while (back < sent) { if (failed) throw failed; await sleep(20); }
      if (ctx) { await sleep(300); ctx.close(); }
      flush(true);
      if (failed) throw failed;
      if (!avi[0].frames) throw new Error("Keine Bilder gelesen");
      const blob = avi[0].finish();
      say(1, "Fertig");
      const name = file.name.replace(/\.[^.]*$/, "").replace(/[\\/:*?"<>|]/g, "_").slice(0, 60) + ".avi";
      const info = { w, h, fps: 1e6 / us, src, frames: avi[0].frames, pictures: sent, quality: Math.round(qSum / Math.max(1, back)), sound: !!(pcm || rec), seconds: (performance.now() - t0) / 1000, fetched: lost, exact, hz: Math.round(hz), bytes: blob.size, length: dur };
      return { file: new File([blob], name, { type: "video/avi" }), info };
    } finally {
      if (hidden) document.removeEventListener("visibilitychange", hidden);
      workers.forEach((k) => k.terminate());
      for (const e of [v, v2]) { e.pause(); e.removeAttribute("src"); e.load(); e.remove(); }
      URL.revokeObjectURL(url);
    }
  }
  const isVideo = (f) => /^video\//.test(f.type) || /\.(mp4|m4v|mov|mkv|webm|avi|mpg|mpeg|3gp|ts|ogv|wmv)$/i.test(f.name);
  // MJPEG AVI small enough for the watch: goes up as it is
  async function fits(f) {
    const b = new DataView(await f.slice(0, 4096).arrayBuffer()), id = (p) => String.fromCharCode(b.getUint8(p), b.getUint8(p + 1), b.getUint8(p + 2), b.getUint8(p + 3));
    if (b.byteLength < 200 || id(0) !== "RIFF" || id(8) !== "AVI ") return false;
    let mjpg = false;
    for (let p = 0; p + 8 < b.byteLength; p++) if (id(p) === "vids" && /^mjpg$/i.test(id(p + 4))) mjpg = true;
    return mjpg && b.getUint32(64, true) <= 512 && b.getUint32(68, true) <= 512;
  }

  // ---------- page on the card ----------
  function page() {
    document.documentElement.lang = "de";
    document.body.innerHTML = `<style>
      :root{color-scheme:dark}*{box-sizing:border-box}
      body{margin:0;min-height:100vh;background:#070b0c;color:#e8f1ef;font:17px/1.5 system-ui,sans-serif;display:grid;place-items:center;padding:24px}
      main{width:min(560px,100%)}h1{font-size:26px;margin:0 0 6px}p{margin:0 0 18px;color:#9db3ae}
      #drop{display:block;border:2px dashed #2f5a50;border-radius:28px;padding:44px 20px;text-align:center;cursor:pointer;background:#0d1615}
      #drop.on{border-color:#35d0a5;background:#10231f}#drop b{display:block;font-size:20px;color:#35d0a5}
      input[type=file]{position:absolute;opacity:0;width:1px;height:1px}label.opt{display:flex;gap:10px;align-items:center;margin:16px 4px}
      label.opt input{width:20px;height:20px;accent-color:#35d0a5}#drop:focus-within{outline:3px solid #35d0a5;outline-offset:3px}
      .job{background:#0d1615;border-radius:20px;padding:14px 18px;margin-top:12px}.job b{display:block;overflow-wrap:anywhere}
      .bar{height:8px;border-radius:4px;background:#1d2b28;margin:10px 0;overflow:hidden}.bar i{display:block;height:100%;width:0;background:#35d0a5}
      .job a{display:inline-block;background:#35d0a5;color:#04110d;font-weight:600;text-decoration:none;border-radius:22px;padding:9px 20px;margin-top:4px}.bad{color:#ff9a8a}
      </style><main><h1>Video für die Uhr</h1><p>Wandelt jedes Video um, das dein Browser abspielen kann. Alles bleibt auf diesem Gerät.</p>
      <label id="drop"><input type="file" accept="video/*,.mkv" multiple><b>Video hierher ziehen</b>oder antippen und auswählen</label>
      <label class="opt"><input type="checkbox" id="wide"> Querformat grösser (Uhr quer halten)</label><div id="jobs"></div></main>`;
    const drop = document.getElementById("drop"), jobs = document.getElementById("jobs");
    let chain = Promise.resolve();
    const start = (files) => { for (const f of files) {
      const j = document.createElement("div"); j.className = "job";
      j.innerHTML = `<b></b><div class="bar"><i></i></div><span aria-live="polite">Wartet</span>`;
      j.firstChild.textContent = f.name; jobs.appendChild(j);
      const bar = j.querySelector("i"), txt = j.querySelector("span");
      chain = chain.then(async () => { try {
        const r = await convert(f, { wide: document.getElementById("wide").checked, progress: (p, t) => { bar.style.width = p * 100 + "%"; txt.textContent = t; } });
        txt.textContent = `Fertig: ${Math.round(r.info.bytes / 1e6)} MB${r.info.sound ? "" : ", ohne Ton"}. Auf der Karte in den Ordner Medien, Videos speichern. `;
        const a = document.createElement("a"); a.textContent = "Speichern"; a.href = URL.createObjectURL(r.file); a.download = r.file.name; j.appendChild(a);
        if (window.showSaveFilePicker) a.onclick = async (e) => { e.preventDefault(); try { const h = await showSaveFilePicker({ suggestedName: r.file.name }), o = await h.createWritable(); a.textContent = "Speichert"; await o.write(r.file); await o.close(); a.textContent = "Gespeichert"; } catch (x) { a.textContent = "Speichern"; if (x.name !== "AbortError") txt.textContent = x.message; } };
      } catch (e) { txt.className = "bad"; txt.textContent = e.message; } });
    } };
    drop.querySelector("input").onchange = (e) => { start([...e.target.files]); e.target.value = ""; };
    window.ondragover = (e) => { e.preventDefault(); drop.classList.add("on"); };
    window.ondragleave = () => drop.classList.remove("on");
    window.ondrop = (e) => { e.preventDefault(); drop.classList.remove("on"); start([...e.dataTransfer.files]); };
  }
  return { convert, isVideo, fits, page };
})();
