// Frequenzfinder (user 29.12.2026). Pure C++ (no Arduino), identical on the watch and in the PC tests. Receive only.
//   Choice (check marks + own entries) -> Plan (steps of one filter width, usual frequencies more often)
//   -> Floor (noise per step, decides «signal») -> Centre (exact frequency from the filter edges)
// Measured 29.12.2026 (PLAN.md): after a jump the level is right within 60 µs, also 868 <-> 433 MHz.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace UltraFinder {
constexpr int firstKHz = 150000, lastKHz = 960000;   // SX1262
constexpr int width = 450;                           // filter 467 kHz, a little overlap
struct Range { int lo = 0, hi = 0; bool on = false; };   // lo == hi: one frequency
constexpr int fixedCount = 6, ownMax = 12;
struct Fixed { const char *name; int lo, hi; };
static const Fixed fixedList[fixedCount] = {
    {"433", 431000, 437000}, {"868", 863000, 870000}, {"315", 314000, 316000}, {"415 + 418", 414000, 419000}, {"Bekannte", 0, 0}, {"Alles", firstKHz, lastKHz}};
constexpr int known = 4, all = 5;                    // «Bekannte» (user 29.12.2026): a list of frequencies, no band
static const int usual[] = {433920, 868350, 315000, 418000};
// Frequencies of remote controls (Flipper Zero list + 868,0/868,3/869,85). The common ones first: of two that
// lie within 150 kHz only the first becomes a step, the filter hears the other one, too.
static const int knownList[] = {433920, 868350, 315000, 418000, 390000, 434420, 868950, 433420, 303875, 310000, 318000, 330000, 300000, 304250,
    307000, 307500, 307800, 309000, 312000, 312100, 313000, 313850, 314000, 314350, 314980, 345000, 348000, 387000, 430000, 430500, 431000,
    431500, 433075, 433220, 433657, 433889, 434075, 434177, 434190, 434390, 434620, 434775, 438900, 440175, 464000, 779000, 868000, 868300,
    868400, 868800, 869850, 906400, 915000, 925000, 928000,
    302757, 303900, 312200, 350000, 467750};                // in Bruce's list, missing until 30.12.2026

struct Choice {
    bool fixed[fixedCount] = {true, true};
    Range own[ownMax];
    int n = 0;
    static bool valid(int lo, int hi) { return lo >= firstKHz && hi <= lastKHz && lo <= hi; }
    bool any() const { for (bool f : fixed) if (f) return true; for (int i = 0; i < n; ++i) if (own[i].on) return true; return false; }
    // Index of the entry, -1 = outside the band, -2 = list full. An existing entry is only switched on.
    int add(int lo, int hi) {
        if (lo > hi) { const int t = lo; lo = hi; hi = t; }
        if (!valid(lo, hi)) return -1;
        for (int i = 0; i < n; ++i) if (own[i].lo == lo && own[i].hi == hi) { own[i].on = true; return i; }
        if (n >= ownMax) return -2;
        own[n].lo = lo; own[n].hi = hi; own[n].on = true;
        return n++;
    }
    void remove(int i) { if (i < 0 || i >= n) return; for (; i + 1 < n; ++i) own[i] = own[i + 1]; --n; }
    // "FF2 110000\n323150 323150 1\n…" one text file, readable
    size_t save(char *out, size_t cap) const {
        size_t k = size_t(snprintf(out, cap, "FF2 "));
        for (bool f : fixed) if (k + 2 < cap) out[k++] = f ? '1' : '0';
        out[k] = 0;
        for (int i = 0; i < n && k + 24 < cap; ++i) k += size_t(snprintf(out + k, cap - k, "\n%d %d %d", own[i].lo, own[i].hi, int(own[i].on)));
        if (k + 6 < cap) k += size_t(snprintf(out + k, cap - k, "\nend\n"));
        return k;
    }
    // A damaged file changes nothing: the defaults stay.
    bool load(const char *s) {
        Choice c;
        const bool old = !strncmp(s, "FF1 ", 4);          // before «Bekannte»: five marks, «Alles» was the fifth
        if ((!old && strncmp(s, "FF2 ", 4)) || !strstr(s, "\nend\n")) return false;
        c.fixed[known] = false;
        for (int i = 0, k = 4; i < fixedCount; ++i) {
            if (old && i == known) continue;
            if (s[k] != '0' && s[k] != '1') return false;
            c.fixed[i] = s[k++] == '1';
        }
        for (const char *p = strchr(s, '\n'); p && strncmp(p, "\nend", 4); p = strchr(p + 1, '\n')) {
            int lo, hi, on;
            if (sscanf(p, "\n%d %d %d", &lo, &hi, &on) != 3) return false;
            const int i = c.add(lo, hi);
            if (i < 0) return false;
            c.own[i].on = on != 0;
        }
        *this = c;
        return true;
    }
};

struct Plan {
    static constexpr int maxGrid = 2100;
    int *khz = nullptr;                      // grid first, usual frequencies behind it
    int grid = 0, extra = 0;
    int pos = 0, xpos = 0, count = 0, stride = 1, shift = 0;
    int every = 6;                           // each 6th look is a usual frequency, with «Bekannte» each 2nd
    uint32_t seed = 1;
    // FF11 (30.12.2026): steps of remembered senders, every 4th look goes to one of them (PC model:
    // as good as every 2nd, unknown senders lose less). Not with long rounds («Alles»): costs others 10-20 %, brings nothing.
    static constexpr int favMost = 8;
    int fav[favMost], favs = 0, favPos = 0, favCount = 0, favEvery = 4;
    int size() const { return grid + extra; }
    static int need(int lo, int hi) { return lo == hi ? 1 : (hi - lo + width - 1) / width; }
    void put(int lo, int hi) {
        const int k = need(lo, hi);
        for (int i = 0; i < k; ++i) {
            const int f = lo + int(int64_t(hi - lo) * (2 * i + 1) / (2 * k));
            bool have = false;               // overlapping choices: nothing twice
            for (int j = 0; j < grid && !have; ++j) have = abs(khz[j] - f) < 60;
            if (!have && grid < maxGrid - 8) khz[grid++] = f;
        }
    }
    void make(const Choice &c, int *mem) {
        khz = mem; grid = extra = pos = xpos = count = shift = 0; stride = 1; every = 6;
        if (c.fixed[all]) put(firstKHz, lastKHz);
        else {
            for (int i = 0; i < known; ++i) if (c.fixed[i]) put(fixedList[i].lo, fixedList[i].hi);
            for (int i = 0; i < c.n; ++i) if (c.own[i].on) put(c.own[i].lo, c.own[i].hi);
        }
        auto more = [&](int f, int gap) {
            for (int j = grid; j < size(); ++j) if (abs(khz[j] - f) < gap) return;
            if (size() < maxGrid) { khz[grid + extra] = f; ++extra; }
        };
        if (c.fixed[known]) {
            const bool alone = !grid;
            for (int i = 0; i < c.n; ++i) if (c.own[i].on && c.own[i].lo == c.own[i].hi) more(c.own[i].lo, 60);
            for (int f : knownList) more(f, 150);
            if (alone) { grid = extra; extra = 0; } else every = 2;
        } else if (grid > 8) {
            for (int f : usual) for (int j = 0; j < grid; ++j) if (abs(khz[j] - f) <= width / 2 + 5) { more(f, 60); break; }
            // with «Alles» the own frequencies stay important
            for (int i = 0; i < c.n; ++i) if (c.own[i].on && c.own[i].lo == c.own[i].hi) more(c.own[i].lo, 60);
        }
    }
    // Only senders inside the chosen frequencies.
    void favour(const int *f, int n) {
        favs = favPos = favCount = 0;
        for (int k = 0; k < n && favs < favMost && size() <= 150; ++k) {
            int b = -1;
            for (int i = 0; i < size(); ++i) if (abs(khz[i] - f[k]) <= 270 && (b < 0 || abs(khz[i] - f[k]) < abs(khz[b] - f[k]))) b = i;
            bool have = b < 0; for (int j = 0; j < favs; ++j) have = have || fav[j] == b;
            if (!have) fav[favs++] = b;
        }
    }
    int next() {
        if (favs && ++favCount % favEvery == 0) { const int i = fav[favPos]; favPos = (favPos + 1) % favs; return i; }
        if (extra && ++count % every == 0) { const int i = grid + xpos; xpos = (xpos + 1) % extra; return i; }
        // Every round visits each step once, in another order: a fixed beat can meet the pauses of a signal for ever.
        const int i = int((int64_t(pos) * stride + shift) % grid);
        if (++pos >= grid) {
            static const int primes[] = {1009, 1013, 1019, 1021, 1031, 1033, 1039, 1049};
            pos = 0; seed = seed * 1664525u + 1013904223u;
            stride = primes[seed >> 29]; if (grid % stride == 0) stride = 1;
            shift = int((seed >> 8) % uint32_t(grid));
        }
        return i;
    }
    int round() const { const int n = grid + (extra ? grid / (every - 1) : 0); return favs ? n + n / (favEvery - 1) : n; }   // looks per round
};

// One look = 24 reads of ~5 µs. The 4th strongest decides: a single wrong read does nothing.
constexpr int reads = 24, rank = 4;
static inline uint8_t lookLevel(const uint8_t *raw, int n) {   // raw = GetRssiInst (dBm = -raw/2), 0 = failed
    uint8_t top[rank]; int k = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t v = raw[i];
        if (!v) continue;
        int j = k < rank ? k++ : (v < top[rank - 1] ? rank - 1 : -1);
        if (j < 0) continue;
        while (j > 0 && top[j - 1] > v) { top[j] = top[j - 1]; --j; }
        top[j] = v;
    }
    return k == rank ? top[rank - 1] : 0;
}
constexpr int least89 = 178;                 // -89 dBm
// Noise of one step, all in 1/16 of 0.5 dB. Falls quickly, rises slowly: a carrier that never ends becomes
// part of the noise, a remote control (seconds) does not.
struct Floor {
    uint16_t f = 0;                          // raw * 16, 0 = never seen
    uint8_t peak = 255, mute = 0;            // strongest level since the last relax(); level of known interference
    static constexpr int above = 24;         // 12 dB over the noise of this step
    static constexpr int least = least89;        // and never weaker than -89 dBm (433 MHz has bursts at -88..-99)
    static constexpr int start = 194;        // -97 dBm: a signal that is already there counts, too
    bool look(uint8_t raw) {
        if (!raw) return false;
        if (raw < peak) peak = raw;
        if (!f) f = uint16_t((raw > start ? raw : start) * 16);
        const bool hit = raw <= least && int(raw) + above <= f / 16 && (!mute || int(raw) + 18 <= mute);
        const int d = int(raw) * 16 - int(f);
        f = uint16_t(int(f) + (d > 0 ? (d + 3) / 4 : hit ? 0 : d / 64));   // larger raw = weaker
        return hit;
    }
    // Would this level be a signal here? Changes nothing.
    bool fresh(uint8_t raw) const { return raw && f && raw <= least && int(raw) + above <= f / 16 && (!mute || int(raw) + 18 <= mute); }
    // Looked closer: no signal. From now on only something 9 dB louder counts on this step …
    void reject(uint8_t raw) { if (raw) mute = raw; }
    // … until the interference has been gone (6 dB weaker) for a while: every 2 s 2 dB more sensitive again.
    void relax() {
        if (mute && int(peak) > int(mute) + 12) mute = mute + 4 > start ? 0 : uint8_t(mute + 4);
        peak = 255;
    }
};

// The display of the watch itself disturbs 863-870 MHz with one short pulse every ~12.9 ms (measured 29.12.2026).
// Before anything else the step is watched for ~8 ms: a real on/off signal is loud in many of the looks.
constexpr int confirmLooks = 40, confirmNeed = 5;
// Exact frequency: levels at -700 … +700 kHz around the step; the filter is flat, so its two edges 10 dB below
// the top stand symmetrically around the sender.
struct Centre {
    static constexpr int points = 29, step = 50;
    uint8_t best[points];
    void clear() { memset(best, 255, sizeof best); }
    static int order(int i, int round) { return (i * 12 + round * 7) % points; }   // no fixed beat here either
    static int offset(int i) { return (i - points / 2) * step; }
    void add(int i, uint8_t raw) { if (raw && raw < best[i]) best[i] = raw; }
    uint8_t top() const { uint8_t t = 255; for (uint8_t b : best) if (b < t) t = b; return t; }
    int find(int khz) const {
        const int t = top(), lim = t + 20;
        int m = 0; while (best[m] != t) ++m;
        int a = m, b = m;                    // a missed point (only pauses seen) inside the filter is skipped, 100 kHz end it
        for (int i = m - 1; i >= 0 && a - i <= 2; --i) if (best[i] <= lim) a = i;
        for (int i = m + 1; i < points && i - b <= 2; ++i) if (best[i] <= lim) b = i;
        auto edge = [&](int in, int out) {
            if (out < 0 || out >= points) return float(offset(in));
            return offset(in) + (offset(out) - offset(in)) * float(lim - best[in]) / float(best[out] - best[in]);
        };
        return khz + int((edge(a, a - 1) + edge(b, b + 1)) / 2 + (edge(a, a - 1) + edge(b, b + 1) < 0 ? -0.5f : 0.5f));
    }
    // FF11: signals with pauses: a point measured in a pause looks too weak and spoils an edge. A filter only falls towards
    // the outside, so each point is at least as strong as every point further out: running maximum from both ends.
    // No assumed filter form (laying a fixed form over the points was worse with another form: 14 instead of 1.5 kHz).
    int hull(int khz) const {
        const int t = top(), lim = t + 20;
        int m = 0; while (best[m] != t) ++m;
        constexpr int most = 13;             // 467 kHz + two tones 95 kHz apart + a little
        int a = m, b = m;
        for (int i = m - 1; i >= 0 && m - i <= most; --i) if (best[i] <= lim) a = i;
        for (int i = m + 1; i < points && i - m <= most; ++i) if (best[i] <= lim) b = i;
        if (b - a > most || !a || b == points - 1) return find(khz);     // two senders, or cut off
        uint8_t l[points], r[points];
        l[0] = best[0]; for (int i = 1; i < points; ++i) l[i] = best[i] < l[i - 1] ? best[i] : l[i - 1];
        r[points - 1] = best[points - 1]; for (int i = points - 2; i >= 0; --i) r[i] = best[i] < r[i + 1] ? best[i] : r[i + 1];
        if (l[a - 1] <= lim || r[b + 1] <= lim) return find(khz);        // something else further out
        const float lo = offset(a) - step * float(lim - l[a]) / float(l[a - 1] - l[a]);
        const float hi = offset(b) + step * float(lim - r[b]) / float(r[b + 1] - r[b]);
        const float c = (lo + hi) / 2;
        return khz + int(c + (c < 0 ? -.5f : .5f));
    }
};
// Signal on a step? Something loud in at least 5 of 40 looks (~8 ms).
// steady: loud in every single look, so for 8 ms without a pause (two tones or a carrier).
template <class Look> static bool confirm(Look &&look, int khz, uint8_t v, bool *steady = nullptr) {
    const int lim = int(v) + 16 < least89 ? int(v) + 16 : least89;
    int k = 0;
    for (int q = 0; q < confirmLooks; ++q) { const uint8_t w = look(khz); k += w && w <= lim; }
    if (steady) *steady = k == confirmLooks;
    return k >= confirmNeed;
}
// 30.12.2026: a key held close to the watch (-34 dBm) also showed up at other frequencies, 38-41 dB weaker. So before
// a weaker hit is recorded, all steps are looked at once more (twice, ~10 ms per 50 steps): is something 30 dB stronger
// on the air right now, that one is the signal. Only what is louder than the usual noise of its step counts (no radio
// mast). «Alles» looks only at the usual and own frequencies. Returns the step or -1.
constexpr int sideRaw = 110, sideGap = 60, sideSteps = 150;   // weaker than -55 dBm; 30 dB
// 30.12.2026 comb: a clock or switching regulator is loud on many frequencies at the same moment, a remote control only
// on its own. Measured: lines at 288-327 MHz, ~5.4 MHz apart, but they wander: so no fixed distance and no locked
// frequency (user: remote controls from China send on 315, 307 … MHz). What counts is «now, about as loud, elsewhere, too».
struct Comb {
    static constexpr int most = 24, apart = 1500, need = 2;   // lines beside the hit; neighbours are one line
    int step[most], n = 0, lines = 0; uint8_t raw[most];
    void add(int i, uint8_t w) {
        for (int j = 0; j < n; ++j) if (step[j] == i) { if (w < raw[j]) raw[j] = w; return; }
        if (n < most) { step[n] = i; raw[n++] = w; }
    }
    bool is(const Plan &p) {
        lines = 0;
        for (int j = 0; j < n; ++j) {
            bool first = true;               // the lowest one of each bunch counts
            for (int k = 0; k < n && first; ++k) first = p.khz[step[k]] >= p.khz[step[j]] || p.khz[step[j]] - p.khz[step[k]] > apart;
            lines += first;
        }
        return lines >= need;
    }
};
constexpr int weakRaw = 120, combGap = 16;   // -60 dBm: louder ones are never taken for interference; 8 dB
template <class Look> static int stronger(Look &&look, const Plan &p, const Floor *floors, int at, uint8_t v, Comb *comb = nullptr, int turns = 2) {
    if (v <= sideRaw) return -1;
    int best = -1; uint8_t top = uint8_t(v - sideGap + 1);
    for (int q = 0; q < turns; ++q) for (int i = p.size() <= sideSteps ? 0 : p.grid; i < p.size(); ++i) {
        if (abs(p.khz[i] - p.khz[at]) < 1000) continue;
        const uint8_t w = look(p.khz[i]);
        if (!w || !floors[i].fresh(w)) continue;
        if (w < top) { top = w; best = i; }
        if (comb && v > weakRaw && abs(int(w) - int(v)) <= combGap && abs(p.khz[i] - p.khz[at]) > Comb::apart) comb->add(i, w);
    }
    return best;
}
// 30.12.2026 exact middle and width: once more with a narrow filter (58.6 kHz), -120 … +120 kHz, ~40 ms.
// Narrow: a remote control (on/off or two tones), its middle is right within a few kHz.
// Wide: as loud at both ends as in the middle = more than 240 kHz: noise of a circuit (307 MHz: 300-400 kHz), no sender.
// Unclear: too weak to tell, never a reason to drop something.
enum Shape { Unclear, Narrow, Wide };
struct Fine {
    static constexpr int points = 17, step = 15, rounds = 10, settleUs = 130;
    static constexpr int endRaw = 184;       // -92 dBm: the ends of a carpet stand clearly above the noise
    uint8_t best[points];
    int mid = 0, width = 0, side = 0;        // side: reaches beyond the lower (-1) or upper (+1) end
    void clear() { memset(best, 255, sizeof best); mid = width = side = 0; }
    static int order(int i, int round) { return (i * 7 + round * 5) % points; }
    static int offset(int i) { return (i - points / 2) * step; }
    void add(int i, uint8_t raw) { if (raw && raw < best[i]) best[i] = raw; }
    uint8_t top() const { uint8_t t = 255; for (uint8_t b : best) if (b < t) t = b; return t; }
    Shape find(int khz) {
        const int t = top(), lim = t + 20;
        if (t > least89 + 6) return Unclear;
        int a = 0, b = points - 1;           // from outside: the two tones of FSK have a gap between them
        while (best[a] > lim) ++a;
        while (best[b] > lim) --b;
        if (!a && b == points - 1) {
            const int ends = best[0] + best[1] > best[b] + best[b - 1] ? best[0] + best[1] : best[b] + best[b - 1];
            return t > weakRaw && ends <= 2 * endRaw ? Wide : Unclear;
        }
        if (!a || b == points - 1) { side = a ? 1 : -1; return Unclear; }
        const float lo = offset(a) - step * float(lim - best[a]) / float(best[a - 1] - best[a]);
        const float hi = offset(b) + step * float(lim - best[b]) / float(best[b + 1] - best[b]);
        const float m = (lo + hi) / 2;
        width = int(hi - lo + 0.5f); mid = khz + int(m + (m < 0 ? -0.5f : 0.5f));
        return Narrow;
    }
};
template <class Look> static Shape fine(Look &&look, int khz, Fine &f, int rounds = Fine::rounds) {
    for (int turn = 0;; ++turn) {
        f.clear();
        for (int q = 0; q < rounds; ++q) for (int k = 0; k < Fine::points; ++k) {
            const int j = Fine::order(k, q), at = khz + Fine::offset(j);
            if (at >= firstKHz && at <= lastKHz) f.add(j, look(at));
        }
        const Shape r = f.find(khz);
        if (!f.side || turn) return r;
        khz += f.side * 4 * Fine::step;      // stands beside: once more, 60 kHz further that way
    }
}
// 30.12.2026 «3./4. Druck fand nichts mehr»: a recording that holds a message but was not good enough no longer makes
// its step 9 dB deaf. Only the third one within 20 s does: then it is something that never stops.
struct Patience {
    struct One { int khz = 0, n = 0; uint32_t at = 0; } v[8];
    bool forgive(int khz, uint32_t now) {
        One *o = &v[0];
        for (One &x : v) { if (x.n && abs(x.khz - khz) <= 150) { o = &x; break; } if (now - x.at > now - o->at || !x.n) o = &x; }
        if (!o->n || abs(o->khz - khz) > 150 || now - o->at > 20000) o->n = 0;
        o->khz = khz; o->at = now;
        if (++o->n < 3) return true;
        o->n = 0; return false;
    }
};
// Peilmodus (Go user 30.12.2026): one frequency held, louder = nearer. A distance in metres is impossible with one
// antenna (power of the sender unknown); 6 dB more = about half the way in the open, walls change that.
struct Track {
    static constexpr int blocks = 120, blockMs = 250, few = 10;   // 30 s; the 10th strongest of ~250 reads: single
    static constexpr int sure = 190, gap = 12;                    // pulses of the own display do nothing. -95 dBm / 6 dB
    uint8_t hist[blocks];                    // raw per block, 0 = nothing measured
    uint8_t top[few]; int k = 0, n = 0, head = -1; uint32_t from = 0; bool open = false;
    uint8_t best = 255;
    Track() { reset(); }
    void reset() { memset(hist, 0, sizeof hist); k = n = 0; head = -1; open = false; best = 255; }
    uint8_t at(int age) const { return age < 0 || age >= blocks || head < 0 ? 0 : hist[(head - age + 2 * blocks) % blocks]; }
    int quiet() const { int q = 0; for (uint8_t h : hist) if (h > q) q = h; return q; }   // weakest block = noise
    bool loud(uint8_t raw) const { return raw && (raw <= sure || int(raw) + gap <= quiet()); }
    // true: a block is complete
    bool add(uint32_t now, uint8_t raw) {
        bool ready = false;
        if (open && now - from >= uint32_t(blockMs)) {
            push(n >= 4 * few && k == few ? top[few - 1] : 0);
            for (uint32_t m = (now - from) / blockMs, i = 1; i < m && i <= uint32_t(blocks); ++i) push(0);   // a gap in time
            open = false; ready = true;
        }
        if (!open) { open = true; from = now; k = n = 0; }
        if (!raw) return ready;
        ++n;
        int j = k < few ? k++ : raw < top[few - 1] ? few - 1 : -1;
        if (j < 0) return ready;
        while (j > 0 && top[j - 1] > raw) { top[j] = top[j - 1]; --j; }
        top[j] = raw;
        return ready;
    }
    // Middle one of the loud blocks between two ages; pauses between two presses are left out. 0 = none
    uint8_t middle(int a, int b) const {
        uint8_t v[blocks]; int c = 0; const int q = quiet();
        for (int i = a; i < b; ++i) {
            const uint8_t h = at(i);
            if (!h || (h > sure && int(h) + gap > q)) continue;
            int j = c++; while (j > 0 && v[j - 1] > h) { v[j] = v[j - 1]; --j; } v[j] = h;
        }
        return c ? v[c / 2] : 0;
    }
    uint8_t level() const { return middle(0, 5); }                // the last 1.25 s
    // +1 nearer, -1 further, 0 the same or unknown: now against 2-6 s ago, at least 3 dB
    int trend() const {
        const int a = level(), b = middle(8, 24);
        return !a || !b ? 0 : b - a >= 6 ? 1 : a - b >= 6 ? -1 : 0;
    }
    // ms between two ticks of the vibration, 0 = no signal
    int beat() const { const int a = level(); if (!a) return 0; const int x = a < 60 ? 60 : a > 200 ? 200 : a; return 150 + (x - 60) * 10; }
private:
    void push(uint8_t raw) {
        head = (head + 1) % blocks; hist[head] = raw;
        const uint8_t l = level(); if (l && l < best) best = l;
    }
};
// A level that stays up for 12 ms (25 until 30.12.2026: the packets of the user's key last only 19 ms) is no on/off signal: two tones (FSK) or a carrier. Fed with the ring entries
// (raw, half µs); drops below 20 µs are single wrong reads.
struct Steady {
    static constexpr uint32_t need = 24000, drop = 40;
    static constexpr uint32_t later = 80000;   // 40 ms: FSK brought nothing here last time. FF11: it no longer switches it off
    int lim = 0; uint32_t up = 0, low = 0, want = need;
    explicit Steady(int top, bool again = false) : lim(top + 24), want(again ? later : need) {}              // 12 dB below the level of the hit
    bool add(uint8_t raw, uint32_t half) {
        if (raw && raw <= lim) { up += low + half; low = 0; }
        else if ((low += half) >= drop) { up = low = 0; }
        return up >= want;
    }
};
// The whole way around the step, ~67 ms.
constexpr int centreRounds = 12;
template <class Look> static void centre(Look &&look, int at, Centre &c) {
    c.clear();
    for (int q = 0; q < centreRounds; ++q) for (int k = 0; k < Centre::points; ++k) {
        const int j = Centre::order(k, q), f = at + Centre::offset(j);
        if (f >= firstKHz && f <= lastKHz) c.add(j, look(f));
    }
}
// user 29.12.2026 «früher aufnehmen»: near a well-known frequency only the two edges of the filter are measured
// (5 points each, ~25 ms instead of 67). 0 = the sender does not stand near here: take the whole way.
constexpr int edgeRounds = 12, edgeFirst = 3, edgePoints = 5;
template <class Look> static int edges(Look &&look, int khz, Centre &c) {
    c.clear();
    constexpr int m = Centre::points / 2;
    for (int q = 0; q < edgeRounds; ++q) for (int k = 0; k <= 2 * edgePoints; ++k) {
        const int z = (k * 4 + q * 3) % (2 * edgePoints + 1);
        const int j = z == 2 * edgePoints ? m : z < edgePoints ? m - edgeFirst - z : m + edgeFirst + z - edgePoints;
        const int f = khz + Centre::offset(j);
        if (f >= firstKHz && f <= lastKHz) c.add(j, look(f));
    }
    const int t = c.top();
    if (t > least89 || c.best[m] > t + 6) return 0;              // stronger beside than here
    for (int i = m - edgeFirst + 1; i < m + edgeFirst; ++i) c.best[i] = uint8_t(t);
    const int lim = t + 20;                                       // both edges must lie inside the measured points
    if (c.best[m - edgeFirst - edgePoints + 1] <= lim || c.best[m + edgeFirst + edgePoints - 1] <= lim) return 0;
    return c.find(khz);
}
// FF11 (Go user 30.12.2026) remembered senders: frequency and kind of a sender that was recorded well once. A hit near
// one of them is recorded there at once, without measuring. "FL1\n868300 1 12\n…end\n": kHz, FSK, number of recordings.
struct Learned {
    static constexpr int most = 8, near = 270, wide = 1700;
    struct One { int khz = 0; bool fsk = false; int hits = 0; bool failed = false; } v[most];
    int n = 0;
    void defaults() { n = 0; }
    int find(int khz, int tol) const { int b = -1; for (int i = 0; i < n; ++i) if (abs(v[i].khz - khz) <= tol && (b < 0 || abs(v[i].khz - khz) < abs(v[b].khz - khz))) b = i; return b; }
    // A repeated sender keeps its first frequency. Full: the one with the fewest recordings goes.
    bool add(int khz, bool fsk) {                                         // true = the file must be written
        const int i = find(khz, 15);
        if (i >= 0 && v[i].fsk == fsk) { v[i].failed = false; if (v[i].hits < 9999) ++v[i].hits; return false; }
        int k = n; if (n < most) ++n; else { k = 0; for (int j = 1; j < n; ++j) if (v[j].hits < v[k].hits) k = j; }
        v[k] = One{khz, fsk, 1, false}; return true;
    }
    size_t save(char *out, size_t cap) const {
        size_t k = size_t(snprintf(out, cap, "FL1"));
        for (int i = 0; i < n && k + 24 < cap; ++i) k += size_t(snprintf(out + k, cap - k, "\n%d %d %d", v[i].khz, int(v[i].fsk), v[i].hits));
        if (k + 6 < cap) k += size_t(snprintf(out + k, cap - k, "\nend\n"));
        return k;
    }
    bool load(const char *s) {                                            // damaged: nothing changes
        Learned c;
        if (strncmp(s, "FL1\n", 4) || !strstr(s, "\nend\n")) return false;
        for (const char *p = strchr(s, '\n'); p && strncmp(p, "\nend", 4); p = strchr(p + 1, '\n')) {
            int f, k, h;
            if (sscanf(p, "\n%d %d %d", &f, &k, &h) != 3 || f < firstKHz || f > lastKHz || c.n >= most) return false;
            c.v[c.n++] = One{f, k != 0, h, false};
        }
        *this = c; return true;
    }
    // Remembered senders worth a try for a hit on this step: close by, or a strong one a little further (overload, mirror).
    int near_(int khz, uint8_t raw, int *out) const {
        int k = 0; for (int i = 0; i < n; ++i) { const int d = abs(v[i].khz - khz); if (!v[i].failed && (d <= near || (raw <= 140 && d <= wide))) out[k++] = i; }
        return k;
    }
};
// Replaces confirm() near a remembered sender, ~2 ms instead of 8: the step and the remembered frequencies are heard in
// turn. Is a remembered one (almost) as loud as the step, it is that sender; otherwise somebody else: measure as usual.
// -2 = nothing there (single pulses), -1 = another signal, else the index.
template <class Look> static int recall(Look &&look, const Learned &l, int khz, uint8_t v) {
    int c[Learned::most]; const int n = l.near_(khz, v, c);
    if (!n) return -1;
    const int lim = int(v) + 16 < least89 ? int(v) + 16 : least89;
    uint8_t best[Learned::most], top = v; memset(best, 255, sizeof best);
    int loud = 0;
    for (int q = 0; q < confirmLooks; ++q) {
        const uint8_t w = look(khz);
        if (!w || w > lim) continue;
        ++loud; if (w < top) top = w;
        for (int k = 0; k < n; ++k) { const uint8_t u = look(l.v[c[k]].khz); if (u && u < best[k]) best[k] = u; }
        if (loud < 5) continue;
        int b = 0; for (int k = 1; k < n; ++k) if (best[k] < best[b]) b = k;
        if (int(best[b]) <= int(top) + 10) return c[b];
        if (loud >= 12) return -1;
    }
    return loud >= confirmNeed ? -1 : -2;
}
// The well-known frequency to try for a step, 0 = none
static inline int wellKnown(int khz, const Choice &c) {
    for (int k : usual) if (abs(k - khz) <= 270) return k;       // by far the most likely one of the neighbours
    for (int k : knownList) if (k == khz) return k;
    for (int i = 0; i < c.n; ++i) if (c.own[i].lo == khz && c.own[i].hi == khz) return khz;
    return 0;
}
// 30.12.2026 «Rückschritt FF9»: the way from the hit to the recording, as short as the signal allows. the user's key sends
// ~130 ms without a pause, then only packets of 19 ms.
//   first ~9 ms: roughly where? A strong key is often heard on a neighbouring step first (PC test: 130 kHz beside).
//   steady (no pause for 4 ms there): the narrow filter needs few rounds, ~20 ms. Still loud afterwards = two tones or a
//     carrier for sure: recorded as FSK at once.
//   strong with pauses: only the edges of the wide filter (~25 ms, as before FF8).
//   weak with pauses: exact middle and width first, interference at 307 MHz was never louder than -75 dBm.
constexpr int strongRaw = 140, steadyRounds = 4, steadyLooks = 20, longPulse = 12000;   // -70 dBm; µs, see Steady
struct Aim { int khz = 0, width = 0, edge = 0;   // edge: middle by the two edges alone, for the log
     uint8_t top = 255; Shape kind = Unclear; bool quick = false, fsk = false; };
// Middle of the points within 6 dB of the strongest, 100 kHz apart; 0 = nothing heard (pause). v becomes the real level.
template <class Look> static int rough(Look &&look, int at, uint8_t &v, bool more = true) {
    constexpr int points = 15, step = 100;
    uint8_t best[points]; memset(best, 255, sizeof best);
    for (int q = 0; q < 3; ++q) for (int k = 0; k < points; ++k) {
        const int j = (k * 4 + q * 7) % points, f = at + (j - points / 2) * step;
        if (f < firstKHz || f > lastKHz) continue;
        const uint8_t w = look(f); if (w && w < best[j]) best[j] = w;
    }
    int m = 0; for (int j = 1; j < points; ++j) if (best[j] < best[m]) m = j;
    if (int(best[m]) > int(v) + 12) return 0;
    int a = m, b = m;
    while (a > 0 && best[a - 1] <= best[m] + 12) --a;
    while (b + 1 < points && best[b + 1] <= best[m] + 12) ++b;
    const uint8_t was = v;
    if (best[m] < v) v = best[m];
    if (more && (!a || b == points - 1)) {   // stands further that way
        const int next = at + (a ? 1 : -1) * points / 2 * step;
        if (const int f = rough(look, next, v, false)) return f;
        v = was;
    }
    return at + (a + b - points / 2 * 2) * step / 2;
}
template <class Look, class Slim> static Aim aim(Look &&look, Slim &&slim, int at, int well, uint8_t v) {
    Aim a; Fine f; Centre c;
    auto exactly = [&](int khz, int rounds) {
        slim(true); a.kind = fine(look, khz, f, rounds); slim(false);
        if (a.kind != Unclear) a.top = f.top();
        if (a.kind == Narrow) { a.khz = f.mid; a.width = f.width; }
    };
    const int near = rough(look, at, v);
    if (near) well = near;
    auto loud = [&](int khz, int n) { int k = 0; for (int q = 0; q < n; ++q) { const uint8_t w = look(khz); k += w && int(w) <= int(v) + 16; } return k == n; };
    const bool strong = v <= strongRaw, steady = near && loud(near, steadyLooks);
    if (steady) {
        exactly(near, steadyRounds);
        a.fsk = a.kind == Narrow && loud(a.khz, steadyLooks / 2);
    } else if (well && !strong) exactly(well, Fine::rounds);
    if (a.kind != Unclear) { a.quick = true; return a; }
    if (well) a.khz = edges(look, well, c);
    a.quick = a.khz != 0;
    if (!a.quick) { centre(look, near ? near : at, c); a.khz = c.find(near ? near : at); }   // around the rough place, not the step
    a.edge = a.khz;
    if (!steady) { const int m = c.hull(a.quick ? well : near ? near : at); if (abs(m - a.khz) <= 60) a.khz = m; }
    a.top = c.top();
    if (!a.quick && !strong && a.top <= least89) { const uint8_t t = a.top; exactly(a.khz, Fine::rounds); if (t < a.top) a.top = t; }
    return a;
}
// within 25 kHz of a usual frequency this one is written, otherwise the measured one in 5-kHz steps
static inline int nice(int khz, const Choice &c) {
    static const int names[] = {433920, 434420, 868000, 868100, 868300, 868350, 868950, 869525, 315000, 418000};
    int best = 26, f = (khz + 2) / 5 * 5;
    for (int i = 0; i < c.n; ++i) if (c.own[i].lo == c.own[i].hi && abs(khz - c.own[i].lo) < best) { best = abs(khz - c.own[i].lo); f = c.own[i].lo; }
    if (best > 25) for (int k : names) if (abs(khz - k) < best) { best = abs(khz - k); f = k; }
    return f;
}
// FSK needs the exact middle (+-5 kHz, MESSWERTE-3): no rounding to usual names
static inline int exact(int khz) { return (khz + 2) / 5 * 5; }
constexpr int sameFsk = 150;                 // two hits of one FSK key lay 115 kHz apart
static inline int folderKHz(int khz) {       // up to 50 kHz beside a usual one: same folder
    for (int k : usual) if (abs(khz - k) <= 50) return k;
    return khz;
}
// FF11 beat of a message (least squares idea, PLAN.md 4c): on = k*T + b, off = k*T - b with k = 1..4, b = error of the
// receiver. Share of the edges that lie on this grid (+-12 % of T) for the best T (120-1300 us) and b. Real messages
// reach 1.00 also with dropouts, interference 0.56 (99 % of 1619 windows).
struct Beat {
    static constexpr int most = 240, least = 24, glitch = 60;
    int n = 0; float v[most + 1];            // + on, - off; dropouts below 60 us are filled up
    void clear() { n = 0; }
    void add(bool on, uint32_t us) {
        if (n && (us < uint32_t(glitch) || (v[n - 1] > 0) == on)) { v[n - 1] += v[n - 1] > 0 ? float(us) : -float(us); return; }
        if (n <= most) v[n++] = on ? float(us) : -float(us);
    }
    float share(float *beat = nullptr) const {
        const int k = n - 2;                 // the first and the last one may be cut
        if (k < least) return 0;
        int top = 0; float bt = 0;
        for (float T = 120; T < 1300; T *= 1.02f) for (int s = 0; s < 5; ++s) {
            static const float shift[] = {0, -.08f, .08f, -.16f, .16f};
            const float inv = 1 / T, b = shift[s]; int c = 0;
            for (int i = 1; i <= k; ++i) {
                const float x = v[i], q = x > 0 ? x * inv - b : -x * inv + b;
                if (q < .88f || q > 4.12f) { if (c + k - i <= top) break; continue; }
                const float d = q - float(int(q + .5f)); c += d < .12f && d > -.12f;
            }
            if (c > top) { top = c; bt = T; }
        }
        if (beat) *beat = bt;
        return float(top) / k;
    }
};
// A message repeats its lengths exactly, interference does not. Judged per group of pulses (pauses below 8 ms):
// a length counts if at least 4 of its group (5 %) lie within 3 % + 8 µs. Measured 29.12.2026: own Flipper
// patterns 95-99 %, interference at 868 MHz 0-55 %, a 1-ms beat at 317.5 MHz (USB of the PC?) up to 87/66 and 78/90 %. The watch drawing its own display looks regular, too
// (~100 µs on, ~195 µs off, one picture = 35-75 ms): known and left out. So is the interference at 307 MHz
// (30.12.2026, without any key): ~76 µs on, only ~10 µs off. No remote control pauses that briefly.
struct Regular {
    static constexpr int most = 400;
    // Enough: the beat alone (sure), the old rule with a fair beat, or lengths as exact as only a message has them (strict):
    // real recordings with unusual lengths reach 95-99/95-100 % at a beat of 0.48, interference never more than 93 % for the pauses.
    static constexpr float sure = .75f, fair = .55f; static constexpr int strict = 95;
    static constexpr int groups = 8;                    // ~10 ms each on the watch (estimated)
    uint32_t v[2][most]; int n[2] = {}, good = 0, own = 0, done = 0;
    Beat beat; float best = 0, period = 0; int tried = 0;
    static int cmp(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
    static int tight(uint32_t *d, int k) {   // per cent, sorts d
        if (!k) return 0;
        qsort(d, size_t(k), 4, cmp);
        const int need = k / 20 > 4 ? k / 20 : 4; int got = 0;
        for (int i = 0, lo = 0, hi = 0; i < k; ++i) {
            const uint32_t w = 8 + d[i] * 3 / 100;
            while (d[lo] + w < d[i]) ++lo;
            if (hi < i) hi = i;
            while (hi < k && d[hi] <= d[i] + w) ++hi;
            got += hi - lo >= need;
        }
        return got * 100 / k;
    }
    void close() {
        bool mine = false, old = false;
        if (n[1] >= 12) {
            const int a = tight(v[1], n[1]), b = tight(v[0], n[0]);
            const uint32_t on = v[1][n[1] / 2], off = n[0] ? v[0][n[0] / 2] : 0;
            mine = (on <= 130 && off >= 170 && off <= 230) || off < 40;
            if (a >= 85 && b >= 80) { if (mine) ++own; else { ++good; old = true; if (a >= strict && b >= strict) ++done; } }
        }
        if (!mine && !done && n[1] >= 12 && (old || tried < groups)) {
            float t = 0; const float s = beat.share(&t);
            if (!old) ++tried;
            if (s > best) { best = s; period = t; }
            if (s >= sure || (old && s >= fair)) ++done;
        }
        beat.clear();
        n[0] = n[1] = 0;
    }
    void add(bool on, uint32_t us) {
        if (!on && us >= 8000) { close(); return; }
        if (n[on] >= most) close();
        if (us > 4000000) us = 4000000;
        v[on][n[on]++] = us; beat.add(on, us);
    }
    bool ok() { close(); return done > 0; }
};
// FF11: how long a recording waits. Nothing like a message in the first 250 ms: interference, back to the search (it used
// to hold the finder for 700 ms). Afterwards 0.7 s of silence end it, as before. Fed with ms since the start.
struct Wait {
    static constexpr uint32_t first = 250, silence = 700, brief = 400, beat = 150; static constexpr int few = 8;
    uint32_t last = 0, mark = 0, pulses = 0, still = silence; bool any = false;   // still = brief for a remembered sender (FF12)
    bool over(uint32_t now, uint32_t p, bool on) {               // true = stop
        if (p >= uint32_t(few)) { if (!any) last = now; any = true; }
        if (now - mark >= beat) { if (p - pulses >= 16 || (on && p == pulses)) last = now; pulses = p; mark = now; }
        return now - last >= (any ? still : first);
    }
};
// Is it the same code again? The first complete frame (between two pauses >= 5 ms) as short/long, hashed.
struct Mark {
    static constexpr int most = 200;
    uint32_t v[most]; int n = 0; bool in = false, ready = false;
    void add(bool on, uint32_t us) {
        if (ready) return;
        if (!on && us >= 5000) { if (in && n >= 15) ready = true; n = 0 + (ready ? n : 0); in = true; return; }
        if (in && n < most) v[n++] = us;
    }
    uint32_t get() const {                   // 0 = no complete frame: never the same
        if (!ready) return 0;
        uint32_t lo = ~0u, hi = 0;
        for (int i = 0; i < n; ++i) { if (v[i] < lo) lo = v[i]; if (v[i] > hi && v[i] < 3000) hi = v[i]; }
        const uint32_t mid = (lo + hi) / 2;
        uint32_t h = 2166136261u ^ uint32_t(n);
        for (int i = 0; i < n; ++i) h = (h ^ (v[i] > mid ? 2u : 1u)) * 16777619u;
        return h ? h : 1;
    }
};
} // namespace UltraFinder
