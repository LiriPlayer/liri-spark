// AVI (MJPEG) frame table for the video player (23.12.2026, Video Stufe 1, PLAN Medien §7.4).
// Header only and free of Arduino types so it runs in the PC test (medien/stufe1/test_avi.cpp).
// Index order: OpenDML 'indx' (all frames, also files > 1 GB with RIFF AVIX parts) -> 'idx1'
// (only the first 1 GB of an OpenDML file) -> scan of the 'movi' chunk headers (slow).
// F needs: read(uint8_t*, size_t) -> bytes, seek(uint32_t) -> bool, position(), size().
// Ausfall: kaputte/abgeschnittene Datei -> nur vollständige Bilder in der Tabelle; Tabelle zu gross
// für den Speicher -> err "Speicher knapp"; kein Bild -> err.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace UltraAvi {
constexpr uint32_t kMaxFrames = 500000; // ~5.8 h at 24 fps, table 4 MB PSRAM at most
using AllocFn = void *(*)(size_t);
using FreeFn = void (*)(void *);
struct Avi {
    uint32_t usPerFrame = 0, frames = 0, w = 0, h = 0;
    uint32_t *off = nullptr; // file offset of each frame's data
    uint32_t *len = nullptr; // byte size of each frame
    const char *err = nullptr;
    const char *index = "-"; // "indx", "idx1" or "scan" (log)
    // first audio track (25.12.2026): 16 bit PCM only, everything else plays silent
    uint32_t *aOff = nullptr;   // file offset of each audio chunk
    uint32_t *aEnd = nullptr;   // audio bytes up to the end of that chunk (running sum)
    uint32_t chunks = 0, rate = 0;
    uint8_t ch = 0;             // 0 = no playable track
};
inline uint32_t le32(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
template <class F> uint32_t rd32(F &f) { uint8_t b[4]; return f.read(b, 4) == 4 ? le32(b) : 0; }
template <class F> bool rdId(F &f, char *id) { id[4] = 0; return f.read((uint8_t *)id, 4) == 4; }
inline bool isVideo(const char *id) { return id[2] == 'd' && (id[3] == 'c' || id[3] == 'b'); }
inline bool isAudio(const char *id) { return id[2] == 'w' && id[3] == 'b'; }
inline void releaseAudio(Avi &a, FreeFn fr) { if (a.aOff) fr(a.aOff); if (a.aEnd) fr(a.aEnd); a.aOff = a.aEnd = nullptr; a.chunks = 0; a.ch = 0; }
inline void release(Avi &a, FreeFn fr) { if (a.off) fr(a.off); if (a.len) fr(a.len); a.off = a.len = nullptr; releaseAudio(a, fr); }
inline bool audioTables(Avi &a, uint32_t count, AllocFn al) {
    a.aOff = (uint32_t *)al((size_t)count * 4);
    a.aEnd = (uint32_t *)al((size_t)count * 4);
    return a.aOff && a.aEnd;
}
inline void addAudio(Avi &a, uint32_t at, uint32_t l) {
    a.aOff[a.chunks] = at;
    a.aEnd[a.chunks] = (a.chunks ? a.aEnd[a.chunks - 1] : 0) + l;
    a.chunks++;
}
// an empty chunk means «same picture again»: it keeps its place, else picture and sound drift apart
inline void addFrame(Avi &a, uint32_t &k, uint32_t at, uint32_t l) {
    if (!l) { if (!k) return; at = a.off[k - 1]; l = a.len[k - 1]; }
    a.off[k] = at; a.len[k] = l; k++;
}
inline bool tables(Avi &a, uint32_t count, AllocFn al) {
    a.off = (uint32_t *)al((size_t)count * 4);
    a.len = (uint32_t *)al((size_t)count * 4);
    return a.off && a.len;
}

// OpenDML super index ('indx' in the video strl): entries point to standard index chunks
// ('ix00'), whose entries hold base offset + offset of each frame's data (behind the chunk header).
template <class F> bool superIndex(F &f, Avi &a, uint32_t indxAt, uint32_t indxLen, AllocFn al, FreeFn fr, bool audio = false) {
    const uint32_t size = f.size();
    uint8_t h[24];
    if (indxLen < 24 || !f.seek(indxAt) || f.read(h, 24) != 24) return false;
    const uint16_t longs = h[0] | h[1] << 8;
    const uint8_t type = h[3];
    const uint32_t n = le32(h + 4);
    if (type != 0 /*AVI_INDEX_OF_INDEXES*/ || longs != 4 || !n || 24 + n * 16 > indxLen) return false;
    uint8_t *sup = (uint8_t *)al((size_t)n * 16);
    if (!sup) return false;
    bool ok = f.read(sup, n * 16) == n * 16;
    // pass 0 counts, pass 1 fills
    uint32_t count = 0;
    for (int pass = 0; ok && pass < 2; ++pass) {
        uint32_t k = 0;
        for (uint32_t i = 0; ok && i < n; ++i) {
            const uint8_t *e = sup + i * 16;
            const uint32_t hi = le32(e + 4), at = le32(e), cl = le32(e + 8);
            if (hi || at + 8 > size || cl < 32) { ok = false; break; } // FAT32: files < 4 GB
            uint8_t ix[32];
            if (!f.seek(at) || f.read(ix, 32) != 32) { ok = false; break; }
            const uint32_t entries = le32(ix + 12);
            const uint64_t base = (uint64_t)le32(ix + 20) | (uint64_t)le32(ix + 24) << 32;
            const uint16_t ixLongs = ix[8] | ix[9] << 8;
            if (ixLongs != 2 || ix[11] != 1 /*AVI_INDEX_OF_CHUNKS*/ || base >> 32) { ok = false; break; }
            if (!pass) { count += entries; continue; }
            // entries: 8 bytes each, read in blocks
            uint8_t blk[512];
            for (uint32_t j = 0; j < entries && k < count;) {
                const uint32_t take = (entries - j) < 64 ? (entries - j) : 64;
                if (f.read(blk, take * 8) != take * 8) { ok = false; break; }
                for (uint32_t q = 0; q < take && k < count; ++q) {
                    const uint32_t o = le32(blk + q * 8), l = le32(blk + q * 8 + 4) & 0x7FFFFFFFu;
                    const uint64_t pos = base + o;
                    if (pos + l > size) { j = entries; i = n; break; } // cut file: keep what is complete
                    if (!audio) addFrame(a, k, (uint32_t)pos, l);
                    else if (l) { addAudio(a, (uint32_t)pos, l); k++; }
                }
                j += take;
            }
        }
        if (!pass) {
            if (!ok || !count) break;
            if (audio) {
                if (!audioTables(a, count, al)) { ok = false; break; }
                continue;
            }
            if (count > kMaxFrames) count = kMaxFrames;
            if (!tables(a, count, al)) { fr(sup); release(a, fr); a.err = "Speicher knapp"; return false; }
        } else if (!audio) a.frames = k;
    }
    fr(sup);
    if (audio) { if (!ok || !a.chunks) { releaseAudio(a, fr); return false; } return true; }
    if (!ok || !a.frames) { release(a, fr); a.frames = 0; return false; }
    a.index = "indx";
    return true;
}

// Legacy index 'idx1' (one read at the end of the first RIFF). false = no usable index.
template <class F> bool idx1(F &f, Avi &a, uint32_t moviAt, uint32_t idxAt, uint32_t idxLen, AllocFn al, FreeFn fr) {
    const uint32_t size = f.size(), n = idxLen / 16;
    if (!n || idxAt + idxLen > size) return false;
    uint8_t *raw = (uint8_t *)al(idxLen);
    if (!raw) return false;
    bool ok = f.seek(idxAt) && f.read(raw, idxLen) == idxLen;
    uint32_t count = 0, sound = 0;
    for (uint32_t i = 0; ok && i < n; ++i) { count += isVideo((const char *)raw + i * 16); sound += isAudio((const char *)raw + i * 16); }
    if (count > kMaxFrames) count = kMaxFrames;
    if (ok && count) ok = tables(a, count, al);
    if (ok && a.ch && (!sound || !audioTables(a, sound, al))) releaseAudio(a, fr); // plays silent
    // offsets are relative to the 'movi' fourcc (usual) or absolute: check with the first entry
    uint32_t base = moviAt - 4, k = 0;
    bool known = false;
    for (uint32_t i = 0; ok && count && i < n; ++i) {
        const uint8_t *e = raw + i * 16;
        const bool snd = a.ch && isAudio((const char *)e);
        if (!snd && !isVideo((const char *)e)) continue;
        const uint32_t o = le32(e + 8), l = le32(e + 12);
        if (!known) {
            known = true;
            char id[5];
            if (!(f.seek(base + o) && rdId(f, id) && !memcmp(id, e, 4))) {
                base = 0;
                if (!(f.seek(o) && rdId(f, id) && !memcmp(id, e, 4))) { ok = false; break; }
            }
        }
        const uint32_t at = base + o + 8;
        if (at + l > size) break; // cut file: keep what is complete
        if (!snd) { if (k < count) addFrame(a, k, at, l); }
        else if (l) addAudio(a, at, l);
    }
    fr(raw);
    if (!ok || !k) { release(a, fr); return false; }
    a.frames = k;
    a.index = "idx1";
    return true;
}

template <class F> Avi open(F &f, AllocFn al, FreeFn fr, uint32_t maxSide) {
    Avi a;
    char id[5];
    const uint32_t size = f.size();
    if (!rdId(f, id) || strcmp(id, "RIFF")) { a.err = "Kein AVI"; return a; }
    rd32(f);
    if (!rdId(f, id) || strcmp(id, "AVI ")) { a.err = "Kein AVI"; return a; }
    uint32_t moviAt = 0, moviEnd = 0, idxAt = 0, idxLen = 0, indxAt = 0, indxLen = 0, aIndxAt = 0, aIndxLen = 0;
    bool videoSeen = false, audioSeen = false;
    // top level: LIST hdrl (avih, LIST strl: strh/strf/indx), LIST movi, idx1
    while (f.position() + 8 <= size) {
        if (!rdId(f, id)) break;
        const uint32_t n = rd32(f), at = f.position();
        if (!strcmp(id, "LIST")) {
            char t[5];
            rdId(f, t);
            if (!strcmp(t, "hdrl")) {
                const uint32_t end = at + n < size ? at + n : size;
                uint32_t p = at + 4;
                while (p + 8 <= end) {
                    char s[5];
                    if (!f.seek(p) || !rdId(f, s)) break;
                    const uint32_t sn = rd32(f), sat = p + 8;
                    if (!strcmp(s, "avih") && sn >= 40) {
                        a.usPerFrame = rd32(f);
                        uint8_t skip[28];
                        f.read(skip, 28); // max bytes/s, padding, flags, total frames, initial, streams, buffer
                        a.w = rd32(f);
                        a.h = rd32(f);
                    } else if (!strcmp(s, "LIST")) {
                        char st[5];
                        rdId(f, st);
                        if (!strcmp(st, "strl")) {
                            // strh (type 'vids'?) then optional indx
                            bool vids = false, auds = false;
                            uint32_t q = sat + 4;
                            const uint32_t qe = sat + sn < end ? sat + sn : end;
                            while (q + 8 <= qe) {
                                char c[5];
                                if (!f.seek(q) || !rdId(f, c)) break;
                                const uint32_t cn = rd32(f);
                                if (!strcmp(c, "strh") && cn >= 4) { char ty[5]; rdId(f, ty); vids = !strcmp(ty, "vids"); auds = !strcmp(ty, "auds"); }
                                else if (!strcmp(c, "strf") && auds && !audioSeen && cn >= 16) {
                                    uint8_t w[16];
                                    if (f.read(w, 16) == 16) {
                                        const uint16_t tag = w[0] | w[1] << 8, bits = w[14] | w[15] << 8;
                                        const uint8_t chn = w[2];
                                        const uint32_t hz = le32(w + 4);
                                        // 1 = PCM, 0xFFFE = extensible (ffmpeg uses it for some layouts, 16 bit = PCM)
                                        if ((tag == 1 || tag == 0xFFFE) && bits == 16 && !w[3] && (chn == 1 || chn == 2) && hz >= 8000 && hz <= 48000) { a.ch = chn; a.rate = hz; }
                                    }
                                }
                                else if (!strcmp(c, "indx") && auds && !audioSeen) { aIndxAt = q + 8; aIndxLen = cn; }
                                else if (!strcmp(c, "indx") && vids && !videoSeen) { indxAt = q + 8; indxLen = cn; }
                                q += 8 + cn + (cn & 1);
                            }
                            if (vids) videoSeen = true;
                            if (auds) audioSeen = true;
                        }
                    }
                    p = sat + sn + (sn & 1);
                }
            } else if (!strcmp(t, "movi") && !moviAt) {
                moviAt = at + 4;
                moviEnd = at + n < size ? at + n : size;
            }
        } else if (!strcmp(id, "idx1") && moviAt) {
            idxAt = at; idxLen = n;
            break;
        }
        if (!f.seek(at + n + (n & 1))) break;
    }
    if (!moviAt) { a.err = "AVI ohne Bilder"; return a; }
    if (!a.usPerFrame || a.usPerFrame > 2000000) { a.err = "Bildrate fehlt"; return a; }
    if (a.w > maxSide || a.h > maxSide) { a.err = "Video zu gross (max 512 px)"; return a; }
    if (indxAt && superIndex(f, a, indxAt, indxLen, al, fr)) {
        if (a.ch && !(aIndxAt && superIndex(f, a, aIndxAt, aIndxLen, al, fr, true))) releaseAudio(a, fr);
        return a;
    }
    if (a.err) return a;
    if (idxAt && idx1(f, a, moviAt, idxAt, idxLen, al, fr)) return a;
    // count video chunks, then fill the table (first RIFF only)
    uint32_t snd = 0;
    for (int pass = 0; pass < 2; ++pass) {
        uint32_t count = 0, sound = 0;
        f.seek(moviAt);
        while (f.position() + 8 <= moviEnd) {
            if (!rdId(f, id)) break;
            const uint32_t n = rd32(f), at = f.position();
            if (!strcmp(id, "LIST")) { f.seek(at + 4); continue; } // 'rec ' lists: step inside
            if (at + n > size) break;                                // cut file: keep what is complete
            if (isVideo(id) && (n || count)) {
                if (!pass) count++;
                else if (count < a.frames) addFrame(a, count, at, n);
                if (count >= kMaxFrames) break;
            } else if (isAudio(id) && n) {
                if (pass && a.ch && a.chunks < snd) addAudio(a, at, n);
                sound++;
            }
            f.seek(at + n + (n & 1));
        }
        if (!pass) {
            if (!count) { a.err = "Keine MJPEG-Bilder"; return a; }
            a.frames = count;
            if (!tables(a, count, al)) { release(a, fr); a.err = "Speicher knapp"; return a; }
            snd = sound;
            if (a.ch && (!snd || !audioTables(a, snd, al))) releaseAudio(a, fr);
        }
    }
    a.index = "scan";
    return a;
}
} // namespace UltraAvi
