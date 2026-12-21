// liri23 · Signalmesser → Modus «OOK»: continuous RSSI stream (~62 k/s) from a sampler task.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. Receive only.
// The sampler calls push() for every sample. It writes a power-of-two ring, publishes one
// display column per 100 ms (strongest level) and one event per signal: 0.3 s before the first
// pulse until 0.4 s quiet after the last one (max. maxUs). Threshold rules as UltraOokTrig.
#pragma once
#include <stdint.h>
#include <string.h>
#include <atomic>
#include <algorithm>

namespace UltraLiveOok {
constexpr uint32_t blockUs = 100000, preUs = 300000, quietUs = 400000;
constexpr uint32_t hold = 3;
constexpr int hist = 4;

// Single producer (sampler), single consumer (foreground). N must be a power of two.
template<class T, uint32_t N> struct Spsc {
    T items[N];
    std::atomic<uint32_t> head{0}, tail{0};
    uint32_t dropped = 0;
    bool put(const T &v) {
        const uint32_t h = head.load(std::memory_order_relaxed);
        if (h - tail.load(std::memory_order_acquire) >= N) { ++dropped; return false; }
        items[h & (N - 1)] = v; head.store(h + 1, std::memory_order_release); return true;
    }
    bool get(T &v) {
        const uint32_t t = tail.load(std::memory_order_relaxed);
        if (t == head.load(std::memory_order_acquire)) return false;
        v = items[t & (N - 1)]; tail.store(t + 1, std::memory_order_release); return true;
    }
    void clear() { head.store(0); tail.store(0); dropped = 0; }
};
struct Column { uint32_t ms; uint8_t raw; uint8_t mark; uint32_t samples; };
struct Event {
    uint32_t startSeq, endSeq;   // sample sequence numbers [start, end)
    uint32_t trigUs, endUs;      // stream time of the first pulse and of the end
    int floorL, thr;
    bool cut;                    // ended by maxUs (signal may continue)
};

struct Stream {
    uint32_t *t = nullptr; uint8_t *raw = nullptr;
    uint32_t mask = 0, maxUs = 5000000;
    std::atomic<uint32_t> seq{0};   // samples written so far
    // detector state (sampler only)
    uint16_t h[256];
    uint32_t hn = 0, blockStart = 0; bool blockOpen = false;
    int floors[hist], spreads[hist], blocks = 0;
    int thr = -1, floorL = 0;
    uint32_t above = 0, aboveT = 0;
    bool active = false; uint32_t evStart = 0, trigT = 0, lastOn = 0;
    uint32_t tail = 0;              // oldest sequence number inside the pre-run
    // display column
    uint32_t colStart = 0, colN = 0; uint8_t colRaw = 0, colMark = 0; bool colOpen = false;
    Spsc<Column, 64> cols;
    Spsc<Event, 8> events;
    uint32_t eventsMade = 0;

    void init(uint32_t *tt, uint8_t *rr, uint32_t capPow2, uint32_t maxEventUs) {
        t = tt; raw = rr; mask = capPow2 - 1; maxUs = maxEventUs; seq.store(0);
        memset(h, 0, sizeof(h)); hn = 0; blockOpen = false; blocks = 0; thr = -1; floorL = 0;
        above = 0; active = false; tail = 0; colOpen = false; colN = 0; colRaw = 0; colMark = 0;
        cols.clear(); events.clear(); eventsMade = 0;
    }
    uint32_t cap() const { return mask + 1; }
    static int pct(const uint16_t *hh, uint32_t total, uint32_t perCent) {
        const uint32_t want = (total * perCent + 99) / 100; uint32_t sum = 0;
        for (int i = 0; i < 256; ++i) { sum += hh[i]; if (sum >= want) return i; }
        return 255;
    }
    void closeBlock(uint32_t ts) {
        // Blocks inside a signal would raise the floor; they are skipped.
        if (hn >= 8 && !active) {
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
    void finish(uint32_t s, uint32_t ts, bool cut) {
        Event e{evStart, s + 1, trigT, ts, floorL, thr, cut};
        events.put(e); ++eventsMade; active = false; above = 0;
    }
    void push(uint32_t ts, uint8_t v) {
        const uint32_t s = seq.load(std::memory_order_relaxed);
        t[s & mask] = ts; raw[s & mask] = v;
        seq.store(s + 1, std::memory_order_release);
        // display column: strongest level (smallest raw, 0 = failed read) per 100 ms
        if (!colOpen) { colOpen = true; colStart = ts; colN = 0; colRaw = 0; colMark = 0; }
        ++colN;
        if (v && (!colRaw || v < colRaw)) colRaw = v;
        if (active) colMark = 1;
        if (ts - colStart >= blockUs) {
            cols.put(Column{ts / 1000, colRaw, colMark, colN}); colOpen = false;
        }
        // pre-run tail (at most 2 steps per sample, never past s)
        if (s == 0) tail = 0;
        for (int k = 0; k < 2 && tail != s && ts - t[tail & mask] > preUs; ++k) ++tail;
        if (!blockOpen) { blockStart = ts; blockOpen = true; }
        if (v) { ++h[255 - v]; ++hn; }
        if (ts - blockStart >= blockUs) closeBlock(ts);
        const bool on = v && thr >= 0 && 255 - int(v) >= thr;
        if (active) {
            if (on) lastOn = ts;
            if (ts - lastOn >= quietUs) finish(s, ts, false);
            else if (ts - trigT >= maxUs || s + 1 - evStart >= cap() - cap() / 8) finish(s, ts, true);
            return;
        }
        if (v) {
            if (on) { if (!above++) aboveT = ts; }
            else above = 0;
        }
        if (above >= hold) { active = true; trigT = aboveT; lastOn = ts; evStart = tail; }
    }
    // Copies [e.startSeq, e.endSeq) into linear arrays with time 0 at the first sample.
    // Returns the count, 0 if the ring already overwrote part of it or out is too small.
    uint32_t copy(const Event &e, uint32_t *ot, uint8_t *oraw, uint32_t outCap, uint32_t &windowUs) const {
        windowUs = 0;
        const uint32_t n = e.endSeq - e.startSeq;
        if (!n || n > outCap) return 0;
        for (uint32_t i = 0; i < n; ++i) { ot[i] = t[(e.startSeq + i) & mask]; oraw[i] = raw[(e.startSeq + i) & mask]; }
        // The sampler kept writing while we copied: valid only if nothing was overwritten.
        if (seq.load(std::memory_order_acquire) - e.startSeq > cap()) return 0;
        const uint32_t base = ot[0];
        for (uint32_t i = 0; i < n; ++i) ot[i] -= base;
        windowUs = ot[n - 1] + 1;
        return n;
    }
};
} // namespace UltraLiveOok
