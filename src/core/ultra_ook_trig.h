// liri18-trig · Impulse → «Auf Impuls»: wait for a pulse, keep 0.3 s before and 2 s after it.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. Receive only.
// Ring buffer of (t, raw) samples. Noise floor per 100-ms block (p20 of L = 255 - raw), threshold
// = lowest floor of the last 4 blocks + max(6 dB, 2 x spread + 3 dB) like UltraOok::levels.
// Trigger = 3 successive valid samples at or above it; failed reads (raw 0) neither count nor reset.
#pragma once
#include <stdint.h>
#include <string.h>
#include <algorithm>

namespace UltraOokTrig {
constexpr uint32_t blockUs = 100000, preUs = 300000, postUs = 2000000;
constexpr uint32_t maxWaitUs = 3600000000;   // 60 min (erhöht von 10 min, chip kann es)
constexpr uint32_t hold = 3;
constexpr int hist = 4;

struct Ring {
    uint32_t *t = nullptr; uint8_t *raw = nullptr; uint32_t cap = 0;
    uint32_t idx = 0;              // next write position
    uint64_t written = 0;          // samples written before the trigger
    uint16_t h[256];
    uint32_t hn = 0, blockStart = 0;
    bool blockOpen = false;
    int floors[hist], spreads[hist], blocks = 0;
    int thr = -1, floorL = 0;      // L threshold, -1 until the first block is done
    uint32_t above = 0, aboveT = 0, aboveIdx = 0;
    bool fired = false, overflow = false;
    uint32_t trigT = 0, startIdx = 0, kept = 0;
    uint32_t tail = 0;             // oldest sample inside the 0.3-s pre-run, kept current while waiting

    void init(uint32_t *tt, uint8_t *rr, uint32_t c) {
        t = tt; raw = rr; cap = c; idx = 0; written = 0; memset(h, 0, sizeof(h)); hn = 0;
        blockOpen = false; blocks = 0; thr = -1; floorL = 0; above = 0;
        fired = overflow = false; trigT = startIdx = kept = 0; tail = 0;
    }
    static int pct(const uint16_t *hh, uint32_t total, uint32_t perCent) {
        const uint32_t want = (total * perCent + 99) / 100; uint32_t sum = 0;
        for (int i = 0; i < 256; ++i) { sum += hh[i]; if (sum >= want) return i; }
        return 255;
    }
    void closeBlock(uint32_t ts) {
        if (hn >= 8) {
            const int p20 = pct(h, hn, 20), p90 = pct(h, hn, 90);
            floors[blocks % hist] = p20; spreads[blocks % hist] = p90 - p20; ++blocks;
            const int k = blocks < hist ? blocks : hist;
            int lo = 255, sp = 255;
            for (int i = 0; i < k; ++i) { lo = std::min(lo, floors[i]); sp = std::min(sp, spreads[i]); }
            int on = 2 * sp + 6; if (on < 12) on = 12;
            floorL = lo; thr = lo + on;
        }
        memset(h, 0, sizeof(h)); hn = 0; blockStart = ts;
    }
    // O(1): no search at the trigger, so the sampling loop has no pause right at the pulse start.
    void fire() {
        fired = true; trigT = aboveT;
        startIdx = tail;
        kept = (idx + cap - startIdx) % cap;
        if (!kept) kept = cap;
    }
    // Returns true when the capture is complete (2 s after the trigger or ring full).
    bool push(uint32_t ts, uint8_t v) {
        t[idx] = ts; raw[idx] = v;
        const uint32_t at = idx;
        idx = idx + 1 == cap ? 0 : idx + 1;
        if (fired) {
            ++kept;
            if (ts - trigT >= postUs) return true;
            if (kept >= cap) { overflow = true; return true; }
            return false;
        }
        ++written;
        // Pre-run tail: at most 2 steps per sample (time per sample >= time per step), never reaches 'at'.
        if (written == 1 || tail == idx) tail = written == 1 ? at : idx;
        for (int k = 0; k < 2 && tail != at && ts - t[tail] > preUs; ++k) tail = tail + 1 == cap ? 0 : tail + 1;
        if (!blockOpen) { blockStart = ts; blockOpen = true; }
        if (v) { ++h[255 - v]; ++hn; }
        if (ts - blockStart >= blockUs) closeBlock(ts);
        if (v) {
            if (thr >= 0 && 255 - int(v) >= thr) { if (!above++) { aboveT = ts; aboveIdx = at; } }
            else above = 0;
        }
        if (above >= hold) fire();
        return false;
    }
    // Moves the kept samples to the start of the arrays and rebases their times to 0.
    // Returns the sample count (0 without trigger) and the window length in µs.
    uint32_t linearize(uint32_t &windowUs) {
        windowUs = 0;
        if (!fired || !kept) return 0;
        const uint32_t n = kept;
        if (startIdx + n <= cap) {
            memmove(t, t + startIdx, size_t(n) * 4); memmove(raw, raw + startIdx, n);
        } else {
            std::rotate(t, t + startIdx, t + cap); std::rotate(raw, raw + startIdx, raw + cap);
        }
        const uint32_t base = t[0];
        for (uint32_t i = 0; i < n; ++i) t[i] -= base;
        windowUs = t[n - 1] + 1;
        trigT -= base;
        return n;
    }
};
} // namespace UltraOokTrig
