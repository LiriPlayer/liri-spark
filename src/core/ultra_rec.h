// E1 (24.12.2026) · Signalmesser: gapless OOK recording. Pure C++ (no Arduino), identical on the watch
// and in the PC tests (vorbereitung/subghz/aufnahme-neu/test). Receive side only.
//   sampler -> Packer -> ring of 16-bit entries (~8 s) -> Slicer -> Edges (RAM) -> .sub text
// All numbers behind the constants: vorbereitung/subghz/aufnahme-neu/MESSWERTE.md.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <atomic>

namespace UltraRec {
// Ring entry: raw<<8 | dt, dt = half µs since the previous entry (0..255), raw = GetRssiInst byte.
// Reads come every ~4.2 µs, each with a new level. Equal levels are stored once per ~100 µs, noise
// (this and the previous level below loudRaw) at half rate, so the ring holds ~8 s.
// raw 0 = no measurement (task paused, failed read): becomes a pause and is counted, never hidden.
struct Ring {
    uint16_t *d = nullptr;
    uint32_t mask = 0;
    std::atomic<uint32_t> head{0};
    void init(uint16_t *p, uint32_t pow2) { d = p; mask = pow2 - 1; head.store(0); }
    void put(uint16_t v) {
        const uint32_t h = head.load(std::memory_order_relaxed);
        d[h & mask] = v; head.store(h + 1, std::memory_order_release);
    }
    uint32_t cap() const { return mask + 1; }
};
struct Packer {   // producer side
    static constexpr uint32_t keep = 200, gap = 200;   // half µs: repeat an equal level / a hole in the sampling
    Ring *r = nullptr;
    uint32_t wait = 0;
    uint8_t last = 0, loudRaw = 0;
    bool any = false;
    void add(uint32_t dt, uint8_t raw) {               // dt = half µs since the previous sample
        if (dt > gap && any) {                         // nobody looked for > 100 µs
            flush(0); last = 0;
            while (dt > 255) { r->put(255); dt -= 255; }
        }
        wait += dt; any = true;
        if (raw == last && wait < keep) return;
        if (raw > loudRaw && last > loudRaw && wait < 14) return;
        flush(255);
        r->put(uint16_t(raw << 8 | wait)); wait = 0; last = raw;
    }
private:
    void flush(uint32_t lim) { while (wait > lim) { const uint32_t k = wait > 255 ? 255 : wait; r->put(uint16_t(last << 8 | k)); wait -= k; } }
};

// One edge store entry: bit 31 = on, 30..23 level (raw/2 -> dBm = -level), 22..0 duration in µs.
constexpr uint32_t maxDur = (1u << 23) - 1;
static inline uint32_t pack(bool on, int level, uint32_t us) { return (on ? 0x80000000u : 0) | uint32_t(level & 255) << 23 | us; }
static inline bool isOn(uint32_t e) { return e >> 31; }
static inline int levelOf(uint32_t e) { return int(e >> 23 & 255); }
static inline uint32_t usOf(uint32_t e) { return e & maxDur; }

// Grows in blocks, no fixed length. get/put callbacks keep it free of the allocator.
struct Edges {
    static constexpr uint32_t per = 32768, maxBlocks = 256;   // 128 KB blocks
    uint32_t *blk[maxBlocks] = {};
    uint32_t n = 0, blocks = 0;
    void *(*take)(size_t) = malloc;
    bool full = false;
    Edges() = default;
    Edges(const Edges &) = delete;
    Edges &operator=(const Edges &) = delete;
    ~Edges() { clear(); }
    void clear() { for (uint32_t i = 0; i < blocks; ++i) free(blk[i]); blocks = n = 0; full = false; }
    uint32_t at(uint32_t i) const { return blk[i / per][i % per]; }
    bool raw(uint32_t e) {
        if (n == blocks * per) {
            void *p = blocks < maxBlocks ? take(size_t(per) * 4) : nullptr;
            if (!p) { full = true; return false; }
            blk[blocks++] = static_cast<uint32_t *>(p);
        }
        blk[n / per][n % per] = e; ++n; return true;
    }
    bool add(bool on, int level, uint64_t us) {
        while (us > maxDur) { if (!raw(pack(on, level, maxDur))) return false; us -= maxDur; }
        return !us || raw(pack(on, level, uint32_t(us)));
    }
};

// Receiver error at very strong levels (373.6 kHz filter): the start of a pulse is seen late.
// Measured: -34 dBm and below 0 µs, -25 dBm 22 µs (half µs here: 44). Between = strongTop.
struct Calib { int strongRaw = 60; int lateHalf = 44; };   // raw 60 = -30 dBm

// Weak pulses (25.12.2026): sums the levels instead of judging single reads (CUSUM). Every 8 µs of noise or
// signal adds its distance to a line just above the noise mean; the sum starts at the edge of the pulse.
// The line follows the noise. Simulated (tmp-rec/sim.cpp): complete down to 7 dB above the noise mean, no
// false pulse in 40 s of pure noise. The old fixed limit was 18 dB above the floor = ~14 dB above the mean.
struct Weak {
    static constexpr int bias = 10 * 16;        // 5 dB above the noise mean (all levels here in 1/16 of 0.5 dB)
    static constexpr int need = 60 * 16;        // evidence for a change
    static constexpr int cap = 40 * 16;         // one read counts at most 20 dB
    int mean = 0;                               // noise mean, set by the slicer
    bool on = false;
    int up = 0, down = 0;
    uint64_t start = 0, end = 0; int64_t sum = 0, sumAt = 0; uint32_t n = 0, nAt = 0;   // sum of L * weight
    void reset() { on = false; up = down = 0; sum = 0; n = 0; }
    int level() const { return nAt ? int((sumAt + nAt / 2) / nAt) : 0; }
    // level L between t-w and t (w half µs, 16 = one new value of the chip). True: pulse start..end complete.
    bool push(uint64_t t, uint32_t w, int L) {
        const int x = L * 16 - mean;
        if (!on) {
            int d = x - bias; if (d > cap) d = cap;
            if (up <= 0) { if (d <= 0) return false; up = 0; start = t - w; sum = 0; n = 0; }
            up += d * int(w) / 16;
            if (up <= 0) { up = 0; return false; }
            sum += int64_t(L) * w; n += w;
            if (up >= need) { on = true; down = 0; }
            return false;
        }
        const int half = (int(sum * 16 / int64_t(n)) - mean) / 2, mid = half > bias ? half : bias;
        int d = mid - x; if (d > cap) d = cap;
        if (down <= 0 && d > 0) { down = 0; end = t - w; sumAt = sum; nAt = n; }
        if (down > 0 || d > 0) down += d * int(w) / 16;
        sum += int64_t(L) * w; n += w;
        if (down >= need) { on = false; up = down = 0; return true; }
        return false;
    }
};

// FSK (25.12.2026): the receiver listens 92 kHz above the channel, so the edge of its filter turns the two
// tones into two levels (upper tone strong = "+", lower tone weak = "-", as in Flipper files). A lower tone
// below the noise already looks like a pause; two tones above it are separated here, inside one pulse.
struct Tones {
    static constexpr uint32_t least = 300;      // half µs: shorter pulses are one tone
    const Ring *ring = nullptr;                 // set = FSK
    uint32_t read = 0;                          // ring index behind the entry being processed
    uint64_t onHalf = 0, splitHalf = 0, sepSum = 0;   // sepSum: separation (0.5 dB) * time
    uint32_t steps = 0;                         // steps of the receiver gain inside a pulse
    uint32_t most = 0; float mostSep = 0;       // changes and separation of the pulse with the most changes
    void clear() { onHalf = splitHalf = sepSum = 0; steps = most = 0; mostSep = 0; }
    // two standard deviations exist: wide 47.6 kHz (~40 dB apart), narrow 2.38 kHz (~5 dB apart)
    // The longest message decides: other senders in the same recording do not count.
    // A handful of changes (noise inside wide-deviation pulses, up to 17 measured) needs a real share of the time.
    bool narrow() const { return most >= 12 && mostSep < 30 && (most >= 40 || splitHalf * 5 > onHalf); }
    // E4 (25.12.2026): the receiver changes its gain inside a strong signal (measured: all levels +8 dB from
    // one read to the next), and near the noise single reads scatter more than the tones are apart. So the two
    // levels are searched from short averages and only for the section up to the next step.
    struct At { uint32_t i; uint64_t t; int l; };   // next entry, time and level before it
    template<class F> void walk(At p, uint64_t b, F f) const {      // f(position before, time, dt, level), false = stop
        while (p.i != read) {
            const At q = p; const uint16_t e = ring->d[p.i & ring->mask]; const uint32_t dt = e & 255; const int L = 255 - int(e >> 8);
            ++p.i; p.t += dt; if (p.t > b) return;
            if (!(e >> 8)) continue;
            p.l = L;
            // equal levels are stored once: the time before the last 8 µs still had the previous level
            if (dt > 24 && q.l >= 0) { if (!f(q, p.t - 16, dt - 16, q.l) || !f(q, p.t, 16u, L)) return; }
            else if (!f(q, p.t, dt < 16 ? dt : 16u, L)) return;
        }
    }
    struct Two { float lo = 0, hi = 0, var = 0; float sep() const { return hi - lo; } };
    // averages of avg half µs between p and b -> two levels that really alternate
    bool levels(At p, uint64_t b, uint32_t avg, Two &o) const {
        uint32_t h[256] = {}, n = 0, aw = 0; uint64_t as = 0; int mn = 255, mx = 0; uint64_t raw2 = 0, raw1 = 0; uint32_t rn = 0;
        auto blocks = [&](auto g) { as = 0; aw = 0; walk(p, b, [&](const At &, uint64_t, uint32_t w, int L) {
            as += uint32_t(L) * w; aw += w; if (aw >= avg) { g(int((as * 2 + aw) / (aw * 2)), aw, L, w); as = 0; aw = 0; } return true; }); };
        blocks([&](int L, uint32_t w, int, uint32_t) { h[L] += w; n += w; if (L < mn) mn = L; if (L > mx) mx = L; });
        if (mx - mn < 5 || n < avg * 6) return false;
        float m = 0, v = 0, lo = 0, hi = 0; uint32_t nl = 0, nh = 0;
        for (int k = mn; k <= mx; ++k) m += float(h[k]) * k;
        m /= n; float mid = m;
        for (int r = 0; r < 12; ++r) {
            float sl = 0, sh = 0; nl = nh = 0;
            for (int k = mn; k <= mx; ++k) if (k < mid) { sl += float(h[k]) * k; nl += h[k]; } else { sh += float(h[k]) * k; nh += h[k]; }
            if (!nl || !nh) return false;
            lo = sl / nl; hi = sh / nh; const float x = (lo + hi) / 2;
            if (x - mid < .01f && mid - x < .01f) break;
            mid = x;
        }
        for (int k = mn; k <= mx; ++k) v += h[k] * (k - m) * (k - m);
        const float sep = hi - lo, between = float(nl) * nh / n * sep * sep;
        if (uint64_t(nl) * 20 < n || uint64_t(nh) * 20 < n || sep < 5 || between < v * .72f) return false;
        int side = 0, cross = 0;                // a single crossing is a step, not a second tone
        blocks([&](int L, uint32_t, int, uint32_t) { const int s = L > mid + sep / 4 ? 1 : L < mid - sep / 4 ? -1 : 0; if (s && s != side) { cross += side != 0; side = s; } });
        if (cross < 2) return false;
        walk(p, b, [&](const At &, uint64_t, uint32_t w, int L) { raw1 += uint32_t(L) * w; raw2 += uint32_t(L * L) * w; rn += w; return true; });
        const float rm = float(raw1) / rn, rv = float(raw2) / rn - rm * rm, q = float(nl) / n;   // scatter of single reads
        o.lo = lo; o.hi = hi; o.var = rv - q * (1 - q) * sep * sep; if (o.var < 0) o.var = 0;
        return true;
    }
    // shortest stretch from p on that shows both tones
    bool find(At p, uint64_t b, Two &o, uint64_t len = 8000) const {
        for (; ; len *= 2) {              // 4 ms .. 256 ms
            const uint64_t e = p.t + len < b ? p.t + len : b;
            for (uint32_t avg = 8; avg <= 128; avg = avg < 32 ? 32 : avg * 2) if (levels(p, e, avg, o)) return true;
            if (e == b || len >= 512000) return false;
        }
    }
    // now = time of the newest entry; a..b = pulse; part(on, from, to)
    template<class P> void split(uint64_t now, uint64_t a, uint64_t b, P part) {
        onHalf += b - a;
        uint32_t i = read; uint64_t t = now;
        const uint32_t head = ring->head.load(std::memory_order_acquire), safe = ring->cap() - 65536;
        while (t > a && read - i < ring->cap() && head - i < safe) { --i; t -= ring->d[i & ring->mask] & 255; }
        if (b - a < least || t > a) { part(true, a, b); return; }
        At p{i, t, -1}; Two z;
        while (p.t < a + 60 && p.i != read) { const uint16_t e = ring->d[p.i++ & ring->mask]; p.t += e & 255; if (e >> 8) p.l = 255 - int(e >> 8); }
        const uint64_t in = b - 60;                          // the edges of the pulse are no levels
        // a long carrier without a second tone: only whole 256 ms windows, otherwise the watch falls behind
        for (uint64_t len = 8000; !find(p, in, z, len); len = 512000) {
            if (p.t + 512000 >= in) { part(true, a, b); return; }
            const uint64_t to = p.t + 256000; while (p.t < to && p.i != read) { const uint16_t e = ring->d[p.i++ & ring->mask]; p.t += e & 255; if (e >> 8) p.l = 255 - int(e >> 8); }
        }
        // Changes wait in q: fewer than four are no second tone, and the last one may turn out to be a step.
        uint64_t q[8], from = a; int qn = 0; uint32_t total = 0; bool st = true, state = true, known = false, first = true;
        auto out = [&](int leave) { while (qn > leave) { if (q[0] > from) { part(st, from, q[0]); from = q[0]; } st = !st; --qn; for (int k = 0; k < qn; ++k) q[k] = q[k + 1]; } };
        auto toggle = [&](uint64_t at) { q[qn++] = at; ++total; state = !state; if (total >= 5) out(1); };
        for (;;) {
            float mid = (z.lo + z.hi) / 2, up = z.hi + z.sep() / 2, dn = z.lo - z.sep() / 2; const float sep = z.sep(), cap = sep * .75f;
            // clean tone: decided after ~20 µs. Noisy: the sum has to grow with the scatter.
            float need = sep * 1.3f; if (z.var * 10 / sep > need) need = z.var * 10 / sep;
            float g = 0, far = 0; uint64_t edge = 0, sect = p.t; At back = p; bool step = false; int pl = -1; uint64_t before = 0;
            walk(p, b, [&](const At &pos, uint64_t at, uint32_t w, int L) {
                const float W = w / 16.f;
                float x = L > up ? L - up : L < dn ? dn - L : -sep / 2;
                if (x > cap) x = cap;
                if (far <= 0) { far = 0; if (x > 0) { back = pos; before = at - w; } }
                if (x > 0 || far > 0) far += x * W;
                if (far >= need * 1.5f) { step = true; return false; }
                float d = L - mid;
                if (!known) { g += (d > cap ? cap : d < -cap ? -cap : d) * W;
                    if (g >= need || g <= -need) { const bool s = g > 0; if (first) { st = state = s; first = false; } else if (s != state) toggle(sect); known = true; g = 0; }
                    pl = L; return true; }
                if (state) d = -d;
                if (d > cap) d = cap;
                if (g <= 0) { g = 0; if (d <= 0) { pl = L;
                        // the level of the present tone follows slowly (~1 ms); a step is far outside
                        if (far <= 0 && d < -sep / 4) { float &v = state ? z.hi : z.lo; v += (L - v) * W / 64.f; mid = (z.lo + z.hi) / 2; up = z.hi + sep / 2; dn = z.lo - sep / 2; }
                        return true; }
                    edge = at - w; if (pl >= 0 && pl != L) { const float f = (mid - pl) / float(L - pl); if (f >= 0 && f <= 1) edge = at - w + uint64_t(f * w); } }
                g += d * W; pl = L;
                if (g >= need) { toggle(edge); g = 0; }
                return true;
            });
            if (!step) break;
            if (before <= sect) before = sect + 1;
            ++steps;
            if (known && qn && q[qn - 1] + 16 >= before) { --qn; --total; state = !state; }
            p = back; const float s0 = sep;
            if (before < in && find(p, in, z) && z.sep() > s0 * .5f && z.sep() < s0 * 2) known = false;
            else {                                           // one tone up to the end: the level moved, the tone did not
                float sum = 0, n = 0; walk(p, p.t + 200 < b ? p.t + 200 : b, [&](const At &, uint64_t, uint32_t w, int L) { sum += float(L) * w; n += w; return true; });
                if (n <= 0) break;
                const float v = sum / n; z.lo = state ? v - s0 : v; z.hi = z.lo + s0; known = true;
            }
            if (p.t <= sect) { const uint16_t e = ring->d[p.i++ & ring->mask]; p.t += e & 255; }   // always forward
        }
        if (total < 4) { part(true, a, b); return; }
        splitHalf += b - a; sepSum += uint64_t(z.sep() * float(b - a));
        if (total > most) { most = total; mostSep = z.sep(); }
        out(0); part(st, from, b);
    }
};

// Streaming slicer. Levels as L = 255 - raw (0.5 dB, larger = stronger).
struct Slicer {
    static constexpr int onDelta = 36;          // 18 dB above the 20 % floor = ~12 dB above the mean noise
    static constexpr uint32_t blockHalf = 20000;  // 10 ms
    static constexpr int hist = 32;             // floor = lowest of the last 32 quiet blocks
    Calib cal;
    Edges *out = nullptr;
    Tones tones;
    // time in half µs since the ring start of this slicer
    uint64_t now = 0, segStart = 0, from = 0;   // from: nothing before this time is recorded
    int prevL = -1;
    uint16_t h[256] = {};
    uint32_t hn = 0; uint64_t blockStart = 0; bool blockOn = false, blockOff = false;
    uint8_t floors[hist] = {}; uint32_t blocks = 0;
    int floorL = -1;
    bool on = false;
    int peak = 0;                               // strongest level of the running pulse
    // FSK: when the receiver changes its gain, the level jumps up 14 dB for ~28 µs (measured). Such a spike
    // is no peak: sus = strongest level that lasted a whole window of 60 µs.
    static constexpr uint32_t lastHalf = 120;
    int sus = 0, winMin = 255; uint64_t winAt = 0;
    void sustain(int L, bool first) {
        if (first) { sus = 0; winMin = 255; winAt = now; }
        if (L < winMin) winMin = L;
        if (now - winAt >= lastHalf) { if (winMin > sus) sus = winMin; winMin = 255; winAt = now; }
    }
    int lastPeak = 0; uint64_t lastOff = 0;
    uint64_t riseCoarse = 0;
    // An edge counts once the next entry confirms it: single reads of the noise jump by 20 dB.
    static constexpr uint32_t holdHalf = 16;
    bool maybeOn = false, maybeOff = false; uint64_t offAt = 0, firstT = 0;
    struct P { uint64_t t; int L; };
    P rise[24]; int rn = 0;                     // around the start of the pulse
    static constexpr uint32_t bk = 64;
    P back[bk]; uint32_t bn = 0;                // latest entries
    uint32_t gaps = 0, pulses = 0; uint64_t gapHalf = 0; bool inGap = false;
    bool failed = false;
    // weak pulses: the fast path above decides alone only from weakTop on
    static constexpr int weakTop = 52;          // peak 26 dB above the floor
    Weak weak; uint16_t means[hist] = {}; int64_t blockSum = 0;
    bool held = false; uint64_t heldStart = 0, heldEnd = 0; int heldL = 0;
    uint32_t weakPulses = 0;

    static int pct20(const uint16_t *hh, uint32_t n) { uint32_t s = 0; for (int i = 0; i < 256; ++i) { s += hh[i]; if (s * 5 >= n) return i; } return 255; }
    void closeBlock() {
        // a block completely inside a carrier says nothing about the noise
        if (hn >= 64 && blockOff) {
            means[blocks % hist] = uint16_t(blockSum * 16 / hn);
            floors[blocks++ % hist] = uint8_t(pct20(h, hn));
            const uint32_t k = blocks < hist ? blocks : hist;
            int lo = 255, m = 255 * 16;
            for (uint32_t i = 0; i < k; ++i) { if (floors[i] < lo) lo = floors[i]; if (means[i] < m) m = means[i]; }
            floorL = lo;
            // lowest block mean + its usual spread; never far above the floor (dense signals)
            weak.mean = m + 12 < (lo + 10) * 16 ? m + 12 : (lo + 10) * 16;
        }
        memset(h, 0, sizeof h); hn = 0; blockSum = 0; blockStart = now; blockOn = on; blockOff = false;
    }
    // Crossing between two entries: the level changed within one read (4.2 µs) before b.t.
    int floorDbm() const { return floorL < 0 ? -100 : (floorL - 255) / 2; }
    static uint64_t cross(const P &a, const P &b, int thr) {
        const uint64_t dt = b.t - a.t < 9 ? b.t - a.t : 9;
        const int span = b.L - a.L;
        if (!span) return b.t;
        const int64_t f = int64_t(dt) * (thr - a.L) / span;
        return b.t - dt + uint64_t(f < 0 ? 0 : f > int64_t(dt) ? int64_t(dt) : f);
    }
    int fine() const {                          // 12 dB below the top, for weak pulses the middle
        const int mid = (peak + floorL) / 2, near = peak - 24;
        return near > mid ? near : mid;
    }
    void emit(bool state, uint64_t a, uint64_t b, int level) {
        if (!out || b <= from) return;
        if (a < from) a = from;
        if (b <= a || failed) return;
        if (state && tones.ring) { tones.split(now, a, b, [&](bool up, uint64_t x, uint64_t y) { store(up, x, y, up ? level : 0); }); return; }
        store(state, a, b, level);
    }
    void store(bool state, uint64_t a, uint64_t b, int level) {
        if (b <= a || failed) return;
        // round on the absolute grid: no drift over a long recording
        const uint64_t us = (b - from + 1) / 2 - (a - from + 1) / 2;
        if (!out->add(state, level, us)) failed = true;
    }
    void begin(uint64_t t) { from = t; if (!on) segStart = t; gaps = pulses = 0; gapHalf = 0; failed = false; tones.clear(); }
    void endPulse(uint64_t end) {
        const int thr = fine();
        uint64_t start = riseCoarse;
        for (int i = 1; i < rn; ++i) if (rise[i].L >= thr && rise[i - 1].L < thr) { start = cross(rise[i - 1], rise[i], thr); break; }
        if (!tones.ring && 255 - peak <= cal.strongRaw && start > segStart + uint32_t(cal.lateHalf)) start -= cal.lateHalf;
        if (start < segStart) start = segStart;
        if (end <= start) { on = false; return; }
        if (peak < floorL + weakTop) { on = false; return; }   // the summing detector has this one
        if (lowerTone(start, peak)) { on = false; return; }
        weak.reset(); held = false;
        emit(false, segStart, start, 0);
        emit(true, start, end, (255 - peak + 1) / 2);
        if (end > from) ++pulses;
        segStart = end; on = false; lastPeak = peak; lastOff = end;
    }
    // FSK: far below the pulse just before = the lower tone
    bool lowerTone(uint64_t start, int L) const { return tones.ring && lastPeak && start - lastOff < 40000 && L < lastPeak - 24; }
    void weakDone() {
        if (!held || on || maybeOn) return;
        held = false;
        if (heldStart < segStart) heldStart = segStart;
        if (heldEnd <= heldStart) return;
        // right after a strong pulse only pulses of comparable strength count (tail of the receiver)
        if (lastPeak && heldStart - lastOff < 20000 && heldL < (lastPeak + floorL) / 2) return;
        if (lowerTone(heldStart, heldL)) return;
        emit(false, segStart, heldStart, 0);
        emit(true, heldStart, heldEnd, (255 - heldL + 1) / 2);
        if (heldEnd > from) { ++pulses; ++weakPulses; }
        segStart = heldEnd;
    }
    void weakPush(uint32_t w, int L) {
        // equal levels are stored once: the time before the last 8 µs still had the previous level
        if (w > 24 && prevL >= 0) { if (weak.push(now - 16, w - 16, prevL)) hold(); w = 16; }
        if (weak.push(now, w, L)) hold();
    }
    void hold() { weakDone(); held = true; heldStart = weak.start; heldEnd = weak.end; heldL = weak.level(); }
    void push(uint16_t e) {
        now += e & 255; ++tones.read;
        const uint8_t raw = uint8_t(e >> 8);
        if (!raw) {
            if (!inGap) { inGap = true; if (now > from) ++gaps; if (on) endPulse(now - (e & 255)); }
            gapHalf += e & 255;
            if (weak.on) { weak.end = now - (e & 255); weak.sumAt = weak.sum; weak.nAt = weak.n; hold(); }
            weakDone(); weak.reset();
            prevL = -1; bn = 0; maybeOn = maybeOff = false; return;
        }
        inGap = false;
        const int L = 255 - raw;
        const P p{now, L};
        ++h[L]; ++hn; blockSum += L; if (on) blockOn = true; else blockOff = true;
        if (floorL >= 0) {
            weakPush(e & 255, L);
            if (!on) {
                int thr = floorL + onDelta;
                // the tail of a strong pulse (30 dB down for ~40 µs) is not a new pulse
                if (lastPeak && now - lastOff < (tones.ring ? 40000 : 20000)) { const int t = tones.ring ? lastPeak - 24 : (lastPeak + floorL) / 2; if (t > thr) thr = t; }
                const bool high = L >= thr;
                if (maybeOn) {
                    if (rn < 24) rise[rn++] = p;
                    if (high && L > peak) peak = L;
                    if (high || now - firstT >= holdHalf) { on = true; maybeOff = false; sustain(L, true); }
                    maybeOn = false;
                } else if (high) {
                    maybeOn = true; firstT = now; peak = L; rn = 0;
                    const uint32_t k = bn < 4 ? bn : 4;
                    for (uint32_t i = 0; i < k; ++i) rise[rn++] = back[(bn - k + i) % bk];
                    rise[rn++] = p;
                    riseCoarse = prevL >= 0 && bn ? cross(back[(bn - 1) % bk], p, thr) : now;
                }
            } else if (rn < 24) rise[rn++] = p;
            if (on) {
                if (L > peak) peak = L;
                int low = fine();
                if (tones.ring) {
                    sustain(L, false);
                    if (maybeOff && sus && L < low) {         // only a spike was higher: the carrier is still there
                        const int was = peak; peak = sus;
                        if (L < fine()) peak = was; else { low = fine(); maybeOff = false; }
                    }
                }
                if (maybeOff && (L < low || now - firstT >= holdHalf)) {
                    maybeOff = false;
                    const uint64_t end = offAt;
                    back[bn++ % bk] = p; prevL = L;
                    endPulse(end); weakDone();
                    if (now - blockStart >= blockHalf) closeBlock();
                    return;
                }
                maybeOff = L < low && prevL >= 0 && bn;
                if (maybeOff) { offAt = cross(back[(bn - 1) % bk], p, low); firstT = now; }
            }
        }
        weakDone();
        back[bn++ % bk] = p; prevL = L;
        if (now - blockStart >= blockHalf) closeBlock();
    }
    void finish() {
        if (on) endPulse(maybeOff ? offAt : now);
        on = maybeOn = false;
        if (weak.on) { weak.end = now; weak.sumAt = weak.sum; weak.nAt = weak.n; hold(); }
        weakDone(); weak.reset();
        emit(false, segStart, now, 0); segStart = now; }
};

// ---- «Ohne Rauschen»: decides from the whole recording, then transforms edge by edge (no second copy) ----
struct Clean {
    static constexpr int bins = 1024;           // 1024 log-spaced duration bins
    static constexpr int maxC = 12;
    struct Cl { uint32_t lo, hi, mean, n; };   // mean in 1/16 µs
    Cl c[2][maxC]; int cn[2] = {};
    int top = 0;                                // level (‑dBm) of the signal
    int weak = 0;                               // short pulses weaker than this are noise
    uint32_t shortest = 0, pulses = 0, dropped = 0, frames = 0;
    bool pattern = false;
    static constexpr uint32_t quiet = 5000;     // pauses above keep their exact length

    // Decides pulse by pulse, always relative to the noise or to the pulse just before. A second, weaker
    // sender is no noise.
    struct Judge {
        const Clean &c; int last = 0; uint64_t off = 1000000; uint32_t part = 0;
        explicit Judge(const Clean &k) : c(k) {}
        void pause(uint32_t e) { off += usOf(e); part = 0; }
        bool noise(uint32_t e) {
            if (part) { part = usOf(e); return false; }              // continuation of a very long pulse
            const int lv = levelOf(e); const uint32_t us = usOf(e);
            const bool bad = us < c.shortest || (lv > c.weak && us < 80) ||     // spike / peak of the noise
                             (lv > c.weak && lv > c.top + 10 && us < 400) ||
                             (last && off < 300 && lv > last + 15) ||          // tail of a strong pulse
                             (last && off < 20000 && lv > last + 12 && us < 150);   // short and far below its message
            if (bad) off += us; else { last = lv; off = 0; part = us; }
            return bad;
        }
    };
    // One to three pulses with 50 ms of silence on both sides are interference if the recording also holds
    // a real message (16 pulses or more). Measured at 433 MHz: bursts every 25.6/51.2/102.4 ms.
    static constexpr uint32_t alone = 50000, few = 3;
    bool message = false;
    // i = first pulse after the silence. Returns the index behind the group, or i if it is to be kept.
    uint32_t lonely(const Edges &in, uint32_t i, Judge j) const {
        uint32_t n = 0; uint64_t off = 0;
        for (; i < in.n; ++i) {
            const uint32_t e = in.at(i);
            if (!isOn(e)) { j.pause(e); off += usOf(e); }
            else if (j.noise(e)) off += usOf(e);
            else { if (++n > few || usOf(e) > 5000) return 0; off = 0; }
            if (off >= alone) return i;
        }
        return i;
    }
    // merged reading: noise pulses become part of the pause around them
    template<class F> void each(const Edges &in, F f) const {
        uint64_t off = 0, on = 0; Judge j(*this); uint32_t skip = 0;
        uint64_t still = alone;                                   // still: silence so far, the start counts as silent
        for (uint32_t i = 0; i < in.n; ++i) {
            const uint32_t e = in.at(i);
            if (message) {
                if (i < skip) { if (isOn(e)) j.noise(e); else j.pause(e); off += usOf(e); still = alone; continue; }
                if (!isOn(e)) still += usOf(e);
                else { Judge p = j; if (p.noise(e)) still += usOf(e);
                       else { if (still >= alone && !on) { const uint32_t k = lonely(in, i, j); if (k > i) { skip = k; --i; continue; } } still = 0; } }
            }
            if (!isOn(e)) j.pause(e);
            if (isOn(e) && !j.noise(e)) { if (off) { f(false, off); off = 0; } on += usOf(e); if (i + 1 < in.n && isOn(in.at(i + 1))) continue; f(true, on); on = 0; }
            else off += usOf(e);
        }
        if (off) f(false, off);
    }
    static int cmp(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
    void clusters(uint32_t *v, uint32_t n, int s) {
        qsort(v, n, 4, cmp);
        cn[s] = 0;
        for (uint32_t i = 0; i < n;) {
            uint32_t j = i + 1; uint64_t sum = v[i];
            // a new length starts where the sorted values jump by more than 12 µs + 6 %
            while (j < n && v[j] - v[j - 1] <= 10 + v[j - 1] / 64) sum += v[j++];
            if (cn[s] < maxC) c[s][cn[s]] = Cl{v[i], v[j - 1], v[j - 1] - v[i] > 24 + v[i] / 32 ? 0 : uint32_t((sum * 16 + (j - i) / 2) / (j - i)), j - i};
            ++cn[s];
            i = j;
        }
    }
    // Returns false if the recording holds no signal above the noise.
    bool learn(const Edges &in, int floorDbm) {
        // noise peaks stay within 25 dB of the 20 % floor (measured: floor -99, strongest -81 dBm)
        weak = -floorDbm - 25; shortest = 30;
        // level: the strongest level that carries real pulses (>= 40 µs) for the most time
        uint32_t lv[256] = {};
        for (uint32_t i = 0; i < in.n; ++i) { const uint32_t e = in.at(i); if (isOn(e) && usOf(e) >= (levelOf(e) > weak ? 80u : 40u)) lv[levelOf(e)] += 1; }
        uint32_t best = 0; top = 0;
        for (int i = 3; i < 252; ++i) { uint32_t s = 0; for (int k = -3; k <= 3; ++k) s += lv[i + k]; if (s > best) { best = s; top = i; } }
        if (!best) return false;
        pulses = dropped = 0; message = false;
        uint32_t all = 0, group = 0;
        for (uint32_t i = 0; i < in.n; ++i) all += isOn(in.at(i));
        each(in, [&](bool on, uint64_t us) { if (on) { ++pulses; if (++group >= 16) message = true; } else if (us >= alone) group = 0; });
        if (!pulses) return false;
        if (message) { pulses = 0; each(in, [&](bool on, uint64_t) { pulses += on; }); }
        dropped = all > pulses ? all - pulses : 0;
        // durations of up to 4096 pulses and pauses
        constexpr uint32_t cap = 4096;
        uint32_t *v[2] = {(uint32_t *)in.take(cap * 4), (uint32_t *)in.take(cap * 4)};
        uint32_t n[2] = {}; frames = 1;
        cn[0] = cn[1] = 0; pattern = false;
        if (v[0] && v[1]) {
            uint32_t k = 0; bool lead = true;
            each(in, [&](bool on, uint64_t us) {
                if (lead && !on) return;
                lead = false; ++k;
                if (!on && us >= quiet) { ++frames; return; }
                if (n[on] < cap) v[on][n[on]++] = uint32_t(us > 1000000 ? 1000000 : us);
            });
            clusters(v[0], n[0], 0); clusters(v[1], n[1], 1);
            // a pattern: few lengths, each seen several times
            auto good = [&](int s) {
                if (cn[s] > maxC || !n[s]) return false;
                uint32_t rare = 0;
                for (int i = 0; i < cn[s]; ++i) if (c[s][i].n < 3) rare += c[s][i].n;
                return rare * 10 <= n[s];
            };
            pattern = n[1] >= 8 && good(0) && good(1);
        }
        free(v[0]); free(v[1]);
        return true;
    }
    uint64_t snap16(bool on, uint64_t us) const {
        if (!pattern || (!on && us >= quiet)) return us * 16;
        for (int i = 0; i < cn[on]; ++i) if (us >= c[on][i].lo && us <= c[on][i].hi && c[on][i].n >= 3 && c[on][i].mean && us * 16 <= c[on][i].mean + 16u * 16 && us * 16 + 16u * 16 >= c[on][i].mean) return c[on][i].mean;
        return us * 16;
    }
    // the fraction is carried on: a long recording does not drift by rounding
    template<class F> void run(const Edges &in, F f) const {
        uint64_t rest = 8;
        each(in, [&](bool on, uint64_t us) { rest += snap16(on, us); const uint64_t v = rest / 16; rest -= v * 16; f(on, v); });
    }
};

// Original: every edge exactly as measured (split entries joined).
template<class F> static void original(const Edges &in, F f) {
    uint64_t acc = 0; bool st = false;
    for (uint32_t i = 0; i < in.n; ++i) {
        const uint32_t e = in.at(i);
        if (acc && isOn(e) != st) { f(st, acc); acc = 0; }
        st = isOn(e); acc += usOf(e);
    }
    if (acc) f(st, acc);
}

// Text writer for Flipper RAW files. put(const char*, size_t) returns false on a write error.
// Starts with the first pulse and ends with the last one (leading/trailing silence is not playable).
template<class Put> struct SubWriter {
    Put put; char buf[1024]; size_t n = 0; unsigned line = 0; uint32_t values = 0; bool ok = true; uint64_t hold = 0;
    explicit SubWriter(Put p) : put(p) {}
    void text(const char *s, size_t k) {
        if (n + k > sizeof buf) flush();
        memcpy(buf + n, s, k); n += k;
    }
    void flush() { if (ok && n) ok = put(buf, n); n = 0; }
    void head(uint32_t hz, const char *preset = "FuriHalSubGhzPresetOok650Async") {
        char b[200];
        const int k = snprintf(b, sizeof b, "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: %lu\nPreset: %s\nProtocol: RAW\n", (unsigned long)hz, preset);
        text(b, size_t(k));
    }
    void value(bool on, uint64_t us) {
        while (us) {
            const uint32_t d = us > 1000000000u ? 1000000000u : uint32_t(us); us -= d;
            char b[32]; int k = 0;
            if (!line) k = snprintf(b, sizeof b, "RAW_Data:");
            k += snprintf(b + k, sizeof b - k, " %s%lu", on ? "" : "-", (unsigned long)d);
            text(b, size_t(k)); ++values;
            if (++line == 512) { text("\n", 1); line = 0; }
        }
    }
    void seg(bool on, uint64_t us) {
        if (!on) { if (values) hold += us; return; }
        if (hold) { value(false, hold); hold = 0; }
        value(true, us);
    }
    bool end() { if (line) text("\n", 1); flush(); return ok && values; }
};
} // namespace UltraRec
