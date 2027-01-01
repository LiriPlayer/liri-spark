#pragma once
// E5 (25.12.2026, user «Go beides»): times of a RAW .sub -> bits as .txt and as a browser page (.html).
// Pure C++ (no Arduino), identical on the watch and in the PC test. Reads only; the .sub is never changed.
// How: for several packet gaps the timing is learned from single packets, every coding is tried on many
// packets, and the model that explains the most (without contradiction) wins. Nothing fits -> «Kodierung
// unklar», then only times are written, never guessed bits.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include <algorithm>
#include <new>
#include "ultra_sub_file.h"

namespace UltraBits {
using Grow = void *(*)(void *, size_t);
enum Code { None, Pwm, Ppm, Man, Nrz };
struct Model {
    Code code = None;
    float s = 0, l = 0;        // Pwm: pulse short/long, Ppm: pause short/long
    float other = 0;           // Pwm: constant pause or period, Ppm: pulse
    int pair = 0;              // Pwm: 0 constant pause, 1 pulse+next pause constant, 2 pause before+pulse constant
    float t = 0, bias = 0;     // Man: half bit, Nrz: bit; pulses are longer by bias, pauses shorter
};
struct Packet { uint32_t first = 0, n = 0, bits = 0, hash = 0; int32_t group = -1; uint16_t unsure = 0; uint8_t lead = 0, phase = 0; };
struct Group { uint32_t packet, count, bits, unsure; int32_t next = -1; };   // next: same bucket while counting
struct Cluster { uint32_t us, count; };
struct Dec { uint32_t sym = 0, bad = 0, unsure = 0, bits = 0; float off = 0; uint8_t lead = 0, phase = 0; };   // off = sum of the distances from the clock

inline uint32_t len(int32_t v) { return v > 0 ? uint32_t(v) : uint32_t(-int64_t(v)); }

// one symbol of Pwm/Ppm: 0, 1 or -1 (not clear). fit = false: the other half does not match
inline int symbol(const int32_t *seg, const Packet &p, const Model &m, uint32_t k, bool &fit) {
    const uint32_t i = p.first + 2 * k, end = p.first + p.n;
    const float on = len(seg[i]);
    const bool hasOff = i + 1 < end;
    const float off = hasOff ? len(seg[i + 1]) : 0;
    float v;
    if (m.code == Pwm) {
        v = on;
        if (m.pair == 0) fit = !hasOff || (off > m.other * 0.55f && off < m.other * 1.45f);
        else if (m.pair == 1) fit = !hasOff || fabsf(on + off - m.other) < m.other * 0.25f;
        else fit = k == 0 || fabsf(on + len(seg[i - 1]) - m.other) < m.other * 0.25f;
    } else {
        v = off;
        fit = on > m.other * 0.55f && on < m.other * 1.45f;
    }
    if (v < m.s * 0.55f || v > m.l * 1.4f) return -1;
    const float r = (v - m.s) / (m.l - m.s);
    if (r > 0.38f && r < 0.62f) return -1;
    return r >= 0.5f;
}
// number of units of one segment, 0 = does not fit
inline int units(int32_t v, const Model &m, float *off = nullptr) {
    const float d = v > 0 ? v - m.bias : len(v) + m.bias, q = d / m.t;
    if (q > 64.4f) return 0;
    const int k = int(q + 0.5f);
    if (k < 1) return 0;
    const float tol = m.code == Man ? 0.35f : std::min(0.42f, 0.27f + 0.012f * k);
    if (off) *off += fabsf(q - k);
    return fabsf(q - k) <= tol ? k : 0;
}
// sink(char) gets '0', '1' or '?'
template<class Sink> inline Dec decode(const int32_t *seg, const Packet &p, const Model &m, Sink sink) {
    Dec d;
    if (m.code == Pwm || m.code == Ppm) {
        const uint32_t n = m.code == Pwm ? (p.n + 1) / 2 : p.n / 2;    // Ppm: the last pulse only closes the packet
        uint32_t lead = m.code == Pwm && m.pair == 2 ? 1 : 0;           // start pulse
        bool fit;
        for (uint32_t k = lead; k < std::min<uint32_t>(n, 3); ++k)      // sync at the beginning
            if (symbol(seg, p, m, k, fit) < 0 || !fit) lead = k + 1;
        d.lead = uint8_t(lead);
        for (uint32_t k = lead; k < n; ++k) {
            const int b = symbol(seg, p, m, k, fit);
            ++d.sym;
            if (b < 0 || !fit) ++d.bad;
            if (b < 0) ++d.unsure;
            sink(b < 0 ? '?' : char('0' + b));
            ++d.bits;
        }
    } else if (m.code == Nrz) {
        for (uint32_t i = p.first; i < p.first + p.n; ++i) {
            int k = units(seg[i], m, &d.off);
            ++d.sym;
            if (!k) { ++d.bad; ++d.unsure; sink('?'); ++d.bits; continue; }
            d.bits += uint32_t(k);
            while (k--) sink(seg[i] > 0 ? '1' : '0');
        }
    } else if (m.code == Man) {
        // 1 = on->off, 0 = off->on (as rtl_433; IEEE 802.3 is the other way round)
        uint32_t wrong[2] = {0, 0};
        for (int run = 0; run < 3; ++run) {
            const int phase = run < 2 ? run : (wrong[1] < wrong[0] ? 1 : 0);
            int half = phase ? 0 : -1;                                  // -1 = nothing pending
            auto put = [&](int lv) {
                if (half < 0) { half = lv; return; }
                const char c = half == lv ? '?' : half ? '1' : '0';
                half = -1;
                if (run < 2) { wrong[run] += c == '?'; return; }
                if (c == '?') { ++d.bad; ++d.unsure; }
                sink(c);
                ++d.bits;
            };
            for (uint32_t i = p.first; i < p.first + p.n; ++i) {
                int k = units(seg[i], m);
                if (run == 2) { units(seg[i], m, &d.off); ++d.sym; if (!k || k > 2) ++d.bad; }
                k = k < 1 ? 1 : k > 2 ? 2 : k;
                while (k--) put(seg[i] > 0);
            }
            if (half > 0) put(0);
            d.phase = uint8_t(phase);
        }
    }
    return d;
}

struct Seen { uint32_t hash, bits, n; };
struct Work {                                                          // on the heap, about 80 KB
    static constexpr uint32_t maxPk = 1536, maxVal = 4096;
    Packet pk[maxPk];
    float a[maxVal], b[maxVal];
    Seen seen[64];
    int32_t bucket[1024];
};
struct Report {
    Model m;
    uint32_t gap = 0, sync = 0;                                        // pauses / pulses from here on separate packets, 0 = none
    Packet *pk = nullptr; uint32_t pkN = 0, pkCap = 0;
    Group *gr = nullptr; uint32_t grN = 0, grCap = 0;
    Cluster on[8], off[8]; int onN = 0, offN = 0;
    float s = 0, sOther = 0, l = 0, lOther = 0, pause = 0, syncUs = 0; // measured means of 0/1, between packets, separating pulse
    uint32_t good = 0;                                                 // packets with bits
    Report() = default;
    Report(const Report &) = delete;
    Report &operator=(const Report &) = delete;
    ~Report() { free(pk); free(gr); }
};

inline float med(const float *v, size_t n) { return n ? v[n / 2] : 0; }
// sorted values -> medians of two groups; false = only one group
inline bool split2(const float *v, size_t n, float &s, float &l) {
    s = l = med(v, n);
    while (n > 8 && v[n - 1] > 5 * med(v, n)) --n;                      // single outliers
    if (n < 4) return false;
    float best = 1.0f; size_t at = 0;
    const size_t few = std::max<size_t>(1, n / 20);
    for (size_t i = few; i + few <= n; ++i) {
        const float r = v[i] / std::max(v[i - 1], 1.f);
        if (r > best) { best = r; at = i; }
    }
    if (!at || best < 1.12f) return false;
    s = med(v, at); l = med(v + at, n - at);
    return l > s * 1.4f;
}
inline uint32_t mix(uint32_t h, char c) { return (h ^ uint8_t(c)) * 16777619u; }

// packets between pauses >= gap or separating pulses >= sync (both 0 = none); f(first, n)
template<class F> inline void packets(const int32_t *seg, size_t n, uint32_t gap, uint32_t sync, F f) {
    size_t i = 0;
    auto isSync = [&](size_t k) { return sync && seg[k] > 0 && len(seg[k]) >= sync; };
    while (i < n) {
        while (i < n && (seg[i] < 0 || isSync(i))) ++i;
        size_t e = i;
        while (e < n && !isSync(e) && !(seg[e] < 0 && gap && len(seg[e]) >= gap) && !(e > i && (seg[e] > 0) == (seg[e - 1] > 0))) ++e;
        size_t q = e;
        if (q > i && seg[q - 1] < 0) --q;
        if (q > i) f(uint32_t(i), uint32_t(q - i));
        i = e > i ? e : i + 1;
    }
}
// chance fits a clock with a mean distance of about 0.13, real signals stay well below
inline bool accepted(const Dec &d, const Packet &p) { return d.bad * 33 <= d.sym && d.bits >= 8 && p.n >= 15 && d.off <= d.sym * 0.11f; }
// how much of the sampled packets the model explains
inline float score(const int32_t *seg, Work &w, uint32_t k, const Model &m) {
    memset(w.seen, 0, sizeof w.seen);
    float sum = 0;
    for (uint32_t i = 0; i < k; ++i) {
        uint32_t h = 2166136261u;
        const Dec d = decode(seg, w.pk[i], m, [&](char c) { h = mix(h, c); });
        if (!accepted(d, w.pk[i])) continue;
        const uint32_t used = w.pk[i].n - std::min<uint32_t>(w.pk[i].n, d.lead * 2u);
        float v = float(used) - 6.f * d.bad;
        Seen &c = w.seen[(h ^ d.bits) & 63];
        if (c.n && c.hash == h && c.bits == d.bits) { v *= 1.3f; ++c.n; }
        else if (!c.n) c = Seen{h, d.bits, 1};
        sum += v;
    }
    return m.code == Nrz ? sum * 0.8f : m.code == Man ? sum * 0.97f : sum;
}
template<class Try> inline void learn(const int32_t *seg, const Packet &p, Work &w, Try attempt) {
    const uint32_t skip = p.n > 28 ? 4 : 0;                             // sync pulse and pause
    const uint32_t end = p.first + p.n;
    size_t na = 0, nb = 0;
    for (uint32_t i = p.first + skip; i < end && na < Work::maxVal && nb < Work::maxVal; ++i) {
        if (seg[i] > 0) w.a[na++] = len(seg[i]);
        else w.b[nb++] = len(seg[i]);
    }
    if (na < 4 || nb < 4) return;
    std::sort(w.a, w.a + na);
    std::sort(w.b, w.b + nb);
    float as, al, bs, bl;
    const bool a2 = split2(w.a, na, as, al), b2 = split2(w.b, nb, bs, bl);
    const float aMid = med(w.a, na);
    const float aLow = med(w.a, size_t(std::upper_bound(w.a, w.a + na, w.a[na / 20] * 1.45f) - w.a));
    const float bLow = med(w.b, size_t(std::upper_bound(w.b, w.b + nb, w.b[nb / 20] * 1.45f) - w.b));
    if (a2 && al < as * 7) {
        Model m;
        m.code = Pwm; m.s = as; m.l = al;
        if (!b2) { m.pair = 0; m.other = bs; attempt(m); }
        for (int pair = 1; pair <= 2; ++pair) {
            size_t k = 0;
            for (uint32_t i = p.first + skip; i + 2 < end && k < Work::maxVal; i += 2)
                w.a[k++] = float(len(seg[i + 1])) + float(len(seg[pair == 1 ? i : i + 2]));
            std::sort(w.a, w.a + k);
            m.pair = pair; m.other = med(w.a, k);
            attempt(m);
        }
    }
    if (b2 && bl < bs * 7) {
        Model m;
        m.code = Ppm; m.s = bs; m.l = bl; m.other = aMid;
        attempt(m);
    }
    const float t0 = (aLow + bLow) / 2, bias = (aLow - bLow) / 2;
    if (t0 < 8 || fabsf(bias) > t0 * 0.45f) return;
    for (int code = Man; code <= Nrz; ++code) {                         // fine tuning of the clock
        Model m, best;
        float low = 1e30f;
        m.code = Code(code); m.bias = bias;
        for (int i = -10; i <= 10; ++i) {
            m.t = t0 * (1 + i * 0.01f);
            float e = 0;
            const uint32_t to = std::min<uint32_t>(p.n, 600);
            for (uint32_t j = skip; j < to; ++j) {
                const int32_t v = seg[p.first + j];
                const float q = (v > 0 ? v - bias : len(v) + bias) / m.t;
                e += std::min(0.5f, fabsf(q - std::max(1.f, floorf(q + 0.5f))));
            }
            if (e < low) { low = e; best = m; }
        }
        attempt(best);
    }
}
inline int clusters(float *v, size_t n, Cluster *out) {                 // frequent times (as rtl_433 -A)
    std::sort(v, v + n);
    int k = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        double sum = 0;
        while (e < n && v[e] <= v[i] * 1.3f + 10) sum += v[e++];
        const Cluster c{uint32_t(sum / double(e - i) + 0.5), uint32_t(e - i)};
        if (size_t(c.count) * 50 >= n) {
            if (k < 8) out[k++] = c;
            else {
                int m = 0;
                for (int j = 1; j < 8; ++j) if (out[j].count < out[m].count) m = j;
                if (c.count > out[m].count) out[m] = c;
            }
        }
        i = e;
    }
    std::sort(out, out + k, [](const Cluster &a, const Cluster &b) { return a.us < b.us; });
    return k;
}
template<class T> inline bool room(T *&p, uint32_t n, uint32_t &cap, Grow grow) {
    if (n < cap) return true;
    const uint32_t want = cap ? cap * 2 : 256;
    void *q = grow(p, want * sizeof(T));
    if (!q) return false;
    p = static_cast<T *>(q); cap = want;
    return true;
}
struct Jump { float ratio; uint32_t gap; };
// alive() is called between the steps (watchdog on the watch)
template<class Alive> inline const char *analyse(const int32_t *seg, size_t n, Report &r, Grow grow, Alive alive) {
    if (!seg || !n) return "Keine Impulse";
    Work *wp = static_cast<Work *>(grow(nullptr, sizeof(Work)));
    if (!wp) return "RAM fehlt";
    struct Release { Work *p; ~Release() { free(p); } } release{wp};
    Work &w = *wp;
    // times of the whole file, evenly sampled
    size_t na = 0, nb = 0;
    const size_t step = 2 * (n / (2 * Work::maxVal) + 1);
    for (size_t i = 0; i < n; i += step)
        for (size_t j = i; j < std::min(n, i + 2); ++j) {
            if (seg[j] > 0) { if (na < Work::maxVal) w.a[na++] = len(seg[j]); }
            else if (nb < Work::maxVal) w.b[nb++] = len(seg[j]);
        }
    r.onN = clusters(w.a, na, r.on);
    r.offN = clusters(w.b, nb, r.off);
    // possible packet gaps: jumps in the sorted pauses, the largest ones
    Jump gaps[7];
    int gn = 0;
    for (size_t i = std::max<size_t>(nb / 2, 1); i < nb; ++i) {
        const Jump j{w.b[i] / std::max(1.f, w.b[i - 1]), uint32_t(sqrtf(w.b[i] * w.b[i - 1]))};
        if (j.ratio < 1.3f) continue;
        if (gn < 7) { gaps[gn++] = j; continue; }
        int m = 0;
        for (int k = 1; k < 7; ++k) if (gaps[k].ratio < gaps[m].ratio) m = k;
        if (gaps[m].ratio < j.ratio) gaps[m] = j;
    }
    // a long pulse may separate the packets instead of a pause (the user 868,5 MHz remote: 13.5 ms)
    uint32_t sync = 0;
    for (size_t i = std::max<size_t>(na / 2, 1); i < na; ++i) {
        const float a = std::max(1.f, w.a[i - 1]);
        if (w.a[i] > a * 3 && i + 1 < na) sync = uint32_t(sqrtf(w.a[i] * a));
    }
    const float typical = med(w.b, nb);
    float best = 0;
    for (int v = 0; v < (gn + 2) * (sync ? 2 : 1); ++v) {
        const int g = v % (gn + 2);
        const uint32_t gap = g < gn ? gaps[g].gap : g == gn ? uint32_t(typical * 8) : 0, by = v < gn + 2 ? 0 : sync;
        uint64_t total = 0;
        uint32_t count = 0;
        packets(seg, n, gap, by, [&](uint32_t, uint32_t k) { if (k >= 15) { total += k; ++count; } });
        if (!count) continue;
        const uint32_t every = uint32_t(std::max<uint64_t>(total / 6000 + 1, count / Work::maxPk + 1));
        uint32_t k = 0, at = 0;
        packets(seg, n, gap, by, [&](uint32_t f, uint32_t m) {
            if (m < 15 || at++ % every || k >= Work::maxPk) return;
            Packet p;
            p.first = f; p.n = std::min<uint32_t>(m, 6001);
            w.pk[k++] = p;
        });
        uint64_t taken = 0;
        for (uint32_t i = 0; i < k; ++i) taken += w.pk[i].n;
        const float share = float(total) / float(std::max<uint64_t>(taken, 1));   // the sample stands for this much of the file
        const uint32_t stride = k / 14 + 1;
        for (uint32_t i = 0; i < k; i += stride) {
            learn(seg, w.pk[i], w, [&](const Model &m) {
                const float s = score(seg, w, k, m) * share;
                if (s > best * 1.001f) { best = s; r.m = m; r.gap = gap; r.sync = by; }
            });
            alive();
        }
    }
    if (!r.m.code) r.gap = uint32_t(std::max(typical * 8, 5000.f));
    // all packets with the chosen model
    const char *err = nullptr;
    uint32_t longest = 0, twice = 0;
    std::fill(w.bucket, w.bucket + 1024, -1);
    packets(seg, n, r.gap, r.sync, [&](uint32_t f, uint32_t k) {
        if (err) return;
        if (!room(r.pk, r.pkN, r.pkCap, grow)) { err = "RAM fehlt"; return; }
        Packet p;
        p.first = f; p.n = k;
        if (r.m.code) {
            uint32_t h = 2166136261u;
            const Dec d = decode(seg, p, r.m, [&](char c) { h = mix(h, c); });
            if (accepted(d, p)) {
                p.bits = d.bits; p.hash = h; p.unsure = uint16_t(std::min<uint32_t>(d.unsure, 65535)); p.lead = d.lead; p.phase = d.phase;
                int32_t &slot = w.bucket[(h ^ h >> 13) & 1023];
                for (int32_t i = slot; i >= 0 && p.group < 0; i = r.gr[i].next) {
                    const Packet &o = r.pk[r.gr[i].packet];
                    if (o.hash == h && o.bits == p.bits) { p.group = i; ++r.gr[i].count; ++twice; }
                }
                if (p.group < 0) {
                    if (!room(r.gr, r.grN, r.grCap, grow)) { err = "RAM fehlt"; return; }
                    p.group = int32_t(r.grN);
                    r.gr[r.grN++] = Group{r.pkN, 1, p.bits, p.unsure, slot};
                    slot = p.group;
                }
                ++r.good;
                longest = std::max(longest, k);
            }
        }
        r.pk[r.pkN++] = p;
        if ((r.pkN & 63) == 0) alive();
    });
    if (err) return err;
    // short packets without a repetition may be chance
    const uint32_t need = r.m.code == Nrz ? 40 : r.good * 4 >= r.pkN ? 23 : 35;                    // more proof between a lot of noise
    if (r.m.code && !twice && longest < need) {
        r.m = Model{}; r.good = 0; r.grN = 0;
        for (uint32_t i = 0; i < r.pkN; ++i) { Packet q; q.first = r.pk[i].first; q.n = r.pk[i].n; r.pk[i] = q; }
    }
    // most frequent content first; the packets get the new numbers through the first packet of their group
    if (r.grN > 1) {
        for (uint32_t i = 0; i < r.pkN; ++i) if (r.pk[i].group >= 0) r.pk[i].group = int32_t(r.gr[r.pk[i].group].packet);
        std::sort(r.gr, r.gr + r.grN, [](const Group &a, const Group &b) { return a.count != b.count ? a.count > b.count : a.packet < b.packet; });
        for (uint32_t i = 0; i < r.grN; ++i) r.pk[r.gr[i].packet].group = -2 - int32_t(i);
        for (uint32_t i = 0; i < r.pkN; ++i) if (r.pk[i].group >= 0) r.pk[i].group = -2 - r.pk[r.pk[i].group].group;
        for (uint32_t i = 0; i < r.pkN; ++i) if (r.pk[i].group < -1) r.pk[i].group = -2 - r.pk[i].group;
    }
    // measured means
    double sum[4] = {}, pause = 0;
    uint32_t c[4] = {}, pn = 0;
    for (uint32_t i = 0; i < r.pkN; ++i) {
        const Packet &p = r.pk[i];
        if (p.group < 0) continue;
        if (i + 1 < r.pkN && p.first + p.n < n && r.pk[i + 1].group == p.group) { pause += len(seg[p.first + p.n]); ++pn; }
        if (r.m.code != Pwm && r.m.code != Ppm) continue;
        const uint32_t k1 = r.m.code == Pwm ? (p.n + 1) / 2 : p.n / 2;
        for (uint32_t k = p.lead; k < k1; ++k) {
            bool fit;
            const int b = symbol(seg, p, r.m, k, fit);
            const uint32_t x = p.first + 2 * k, y = r.m.code == Pwm && r.m.pair == 2 ? x - 1 : x + 1;
            if (b < 0 || !fit || y >= p.first + p.n) continue;
            sum[b * 2] += len(seg[x]); ++c[b * 2];
            sum[b * 2 + 1] += len(seg[y]); ++c[b * 2 + 1];
        }
    }
    r.s = c[0] ? float(sum[0] / c[0]) : 0; r.sOther = c[1] ? float(sum[1] / c[1]) : 0;
    r.l = c[2] ? float(sum[2] / c[2]) : 0; r.lOther = c[3] ? float(sum[3] / c[3]) : 0;
    if (r.sync) {
        double t = 0; uint32_t k = 0;
        for (size_t i = 0; i < n; ++i) if (seg[i] > 0 && len(seg[i]) >= r.sync) { t += len(seg[i]); ++k; }
        r.syncUs = k ? float(t / k) : 0;
        pn = 0;                                                        // the pulse separates, not a pause
    }
    r.pause = pn ? float(pause / pn) : 0;
    return nullptr;
}

// ---- output ----
struct Meta {
    const char *name = "", *source = "", *made = "";                   // name without ending, full path, date or ""
    uint32_t hz = 0, dev = 0;
    const char *preset = "", *protocol = "RAW";
    uint64_t spanUs = 0;
    bool fsk = false;
};
struct Key { char hex[52] = {}; uint32_t bit = 0, te = 0; char bits[132] = {}; };   // «Flipper SubGhz Key File»
inline bool readKey(const uint8_t *b, size_t n, Key &k) {
    char row[96];
    for (size_t i = 0; i < n;) {
        size_t e = i, m = 0;
        while (e < n && b[e] != '\n') { if (m < sizeof row - 1 && b[e] != '\r') row[m++] = char(b[e]); ++e; }
        row[m] = 0; i = e + 1;
        if (!strncmp(row, "Bit:", 4)) k.bit = uint32_t(strtoul(row + 4, nullptr, 10));
        else if (!strncmp(row, "TE:", 3)) k.te = uint32_t(strtoul(row + 3, nullptr, 10));
        else if (!strncmp(row, "Key:", 4)) { const char *q = row + 4; while (*q == ' ') ++q; snprintf(k.hex, sizeof k.hex, "%.51s", q); }
    }
    char all[129];
    size_t m = 0;
    for (const char *q = k.hex; *q && m + 4 < sizeof all; ++q) {
        const char c = char(*q | 32);
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) continue;
        for (int i = 3; i >= 0; --i) all[m++] = char('0' + (v >> i & 1));
    }
    all[m] = 0;
    const size_t use = k.bit && k.bit < m ? k.bit : m;
    memcpy(k.bits, all + m - use, use + 1);
    return m > 0;
}
template<class Put> struct Out {                                       // collects small pieces
    Put put;
    bool ok = true;
    size_t n = 0;
    char buf[2048];
    explicit Out(Put p) : put(p) {}
    void raw(const char *s, size_t k) {
        while (k) {
            const size_t m = std::min(k, sizeof buf - n);
            memcpy(buf + n, s, m); n += m; s += m; k -= m;
            if (n == sizeof buf) flush();
        }
    }
    void flush() { if (n && ok) ok = put(buf, n); n = 0; }
    void s(const char *t) { raw(t, strlen(t)); }
    void c(char x) { raw(&x, 1); }
    void f(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        char t[256];
        va_list a;
        va_start(a, fmt);
        const int k = vsnprintf(t, sizeof t, fmt, a);
        va_end(a);
        if (k > 0) raw(t, std::min<size_t>(size_t(k), sizeof t - 1));
    }
    void js(const char *t) {                                            // JSON string, safe inside <script>
        c('"');
        for (; *t; ++t) {
            const uint8_t u = uint8_t(*t);
            if (u < 32 || u == '"' || u == '\\' || u == '<' || u == '>' || u == '&') f("\\u%04x", unsigned(u));
            else c(*t);
        }
        c('"');
    }
};
inline const char *codeName(const Model &m) {
    return m.code == Pwm ? "PWM (Pulsl\xC3\xA4nge)" : m.code == Ppm ? "PPM (Pausenl\xC3\xA4nge)" : m.code == Man ? "Manchester" :
           m.code == Nrz ? "NRZ (fester Takt)" : "unklar";
}
inline void ms(char *b, size_t n, double us) {
    snprintf(b, n, "%.1f ms", us / 1000);
    for (char *q = b; *q; ++q) if (*q == '.') *q = ',';
}
// the very last pulse of 24 + 1 bits only closes the packet
inline bool closing(const Report &r, uint32_t bits) { return r.m.code == Pwm && r.m.pair != 2 && bits % 4 == 1 && bits > 8; }
struct Bits { char *p = nullptr; ~Bits() { free(p); } };
inline char *bitText(const int32_t *seg, const Report &r, uint32_t g, Grow grow) {
    const uint32_t n = r.gr[g].bits;
    char *b = static_cast<char *>(grow(nullptr, n + 1));
    if (!b) return nullptr;
    uint32_t k = 0;
    decode(seg, r.pk[r.gr[g].packet], r.m, [&](char c) { if (k < n) b[k++] = c; });
    b[k] = 0;
    return b;
}
template<class O> inline void hexRow(O &o, const char *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 4) {
        int v = 0;
        bool bad = false;
        for (uint32_t k = 0; k < 4; ++k) { const char c = i + k < n ? b[i + k] : '0'; bad |= c == '?'; v = v * 2 + (c == '1'); }
        if (i && i % 8 == 0) o.c(' ');
        o.c(bad ? '?' : "0123456789ABCDEF"[v]);
    }
}
template<class O> inline void bitRows(O &o, const char *b, uint32_t n, const char *indent) {
    for (uint32_t i = 0; i < n; ++i) {
        if (i && i % 32 == 0) { o.c('\n'); o.s(indent); }
        else if (i && i % 4 == 0) o.c(' ');
        o.c(b[i]);
    }
    o.c('\n');
}
inline void letter(uint32_t g, char *b) {                              // A..Z, AA.. (at most 7 letters)
    char t[8];
    int k = 0;
    for (uint32_t v = g + 1; v; v = (v - 1) / 26) t[k++] = char('A' + (v - 1) % 26);
    while (k) *b++ = t[--k];
    *b = 0;
}
// receiver line for rtl_433; option names and the meaning of short/long checked in its flex.c / pulse_slicer.c
inline void rtl(char *b, size_t n, const Meta &m, const Report &r) {
    b[0] = 0;
    if (!r.m.code) return;
    const unsigned long gap = r.gap ? r.gap : 50000, reset = (unsigned long)std::max(r.pause * 1.5f, gap * 1.5f);
    const char *kind = m.fsk ? "FSK" : "OOK";
    const unsigned long hz = m.hz;
    char sync[24] = "";
    if (r.syncUs > 0) snprintf(sync, sizeof sync, ",y=%.0f", double(r.syncUs));
    if (r.m.code == Pwm)
        snprintf(b, n, "rtl_433 -f %lu -R 0 -X \"n=Uhr,m=%s_PWM,s=%.0f,l=%.0f,g=%lu,r=%lu%s,invert\"", hz, kind, double(r.m.s), double(r.m.l), gap, reset, sync);
    else if (r.m.code == Ppm)   // rtl_433 has no FSK_PPM
        snprintf(b, n, "rtl_433 -f %lu -R 0 -X \"n=Uhr,m=OOK_PPM,s=%.0f,l=%.0f,g=%lu,r=%lu\"", hz, double(r.m.s), double(r.m.l), gap, reset);
    else if (r.m.code == Man)
        snprintf(b, n, "rtl_433 -f %lu -R 0 -X \"n=Uhr,m=%s_MC_ZEROBIT,s=%.0f,l=0,r=%lu\"", hz, kind, double(r.m.t), gap);
    else snprintf(b, n, "rtl_433 -f %lu -R 0 -X \"n=Uhr,m=%s_PCM,s=%.0f,l=%.0f,g=%lu,r=%lu\"", hz, kind, double(r.m.t), double(r.m.t), gap, reset);
    if (r.m.code == Ppm && m.fsk) b[0] = 0;
}
template<class O> inline void codeRows(O &o, const Report &r, const char *pre, const char *post) {
    auto row = [&](const char *t) { o.s(pre); o.s(t); o.s(post); };
    char t[160];
    const Model &m = r.m;
    if (m.code == Pwm || m.code == Ppm) {
        const char *w = m.code == Pwm && m.pair == 2 ? "aus davor" : "aus";
        snprintf(t, sizeof t, "0 = %.0f \xC2\xB5s an, %.0f \xC2\xB5s %s", double(r.s), double(r.sOther), w); row(t);
        snprintf(t, sizeof t, "1 = %.0f \xC2\xB5s an, %.0f \xC2\xB5s %s", double(r.l), double(r.lOther), w); row(t);
    } else if (m.code == Man) {
        snprintf(t, sizeof t, "Halbes Bit = %.0f \xC2\xB5s", double(m.t)); row(t);
        row("1 = an, dann aus / 0 = aus, dann an (IEEE 802.3: umgekehrt)");
    } else if (m.code == Nrz) {
        snprintf(t, sizeof t, "1 Bit = %.0f \xC2\xB5s (%.0f Bit/s), 1 = an, 0 = aus", double(m.t), 1e6 / double(m.t)); row(t);
    }
    if (r.syncUs > 0) { snprintf(t, sizeof t, "Trennpuls zwischen den Paketen = %.0f \xC2\xB5s an", double(r.syncUs)); row(t); }
}
template<class O> struct Hold {                                        // the writer lives on the heap, not on the task stack
    void *mem; O *o = nullptr;
    template<class P> Hold(Grow grow, P put) : mem(grow(nullptr, sizeof(O))) { if (mem) o = new (mem) O(put); }
    ~Hold() { if (o) o->~O(); free(mem); }
};
template<class Put> inline bool text(const int32_t *seg, size_t n, const Meta &m, const Report &r, const Key *key, Grow grow, Put put) {
    Hold<Out<Put>> hold(grow, put);
    if (!hold.o) return false;
    Out<Put> &o = *hold.o;
    char t[32], l[8];
    o.s("SIGNAL       "); o.s(m.name); o.s("\nQuelle       "); o.s(m.source); o.c('\n');
    if (m.made[0]) { o.s("Umgewandelt  "); o.s(m.made); o.c('\n'); }
    o.f("Frequenz     %lu,%03lu MHz\n", (unsigned long)(m.hz / 1000000), (unsigned long)(m.hz % 1000000 / 1000));
    if (!m.fsk) o.s("Modulation   OOK (Tr\xC3\xA4ger an/aus)\n");
    else if (m.dev) o.f("Modulation   2-FSK, Hub \xC2\xB1%lu,%02lu kHz (an = oberer, aus = unterer Ton)\n", (unsigned long)(m.dev / 1000), (unsigned long)(m.dev % 1000 / 10));
    else o.s("Modulation   2-FSK (an = oberer, aus = unterer Ton)\n");
    if (key) {
        const uint32_t bits = uint32_t(strlen(key->bits));
        o.s("Protokoll    "); o.s(m.protocol); o.f("\nBits         %lu\n", (unsigned long)bits);
        if (key->te) o.f("Takt         %lu \xC2\xB5s\n", (unsigned long)key->te);
        o.s("\nPAKET A\nBits  "); bitRows(o, key->bits, bits, "      ");
        o.s("Hex   "); o.s(key->hex); o.s("\n\nDiese Datei enth\xC3\xA4lt das Protokoll statt der Zeiten (Flipper Key File).\n");
        o.flush();
        return o.ok;
    }
    ms(t, sizeof t, double(m.spanUs));
    o.f("Dauer        %s, %lu Impulse\n", t, (unsigned long)((n + 1) / 2));
    o.f("Kodierung    %s\n", codeName(r.m));
    codeRows(o, r, "             ", "\n");
    if (r.m.code) {
        o.f("Pakete       %lu mit Bits, %lu verschiedene", (unsigned long)r.good, (unsigned long)r.grN);
        if (r.pause > 0) { ms(t, sizeof t, double(r.pause)); o.f(", Pause %s", t); }
        o.c('\n');
        if (r.pkN > r.good) o.f("             %lu Teile ohne lesbare Bits (St\xC3\xB6rung, Vorspann, abgeschnitten)\n", (unsigned long)(r.pkN - r.good));
        o.s("\nDie Bits sind aus den Zeiten berechnet. ? = nicht eindeutig.\n0 und 1 k\xC3\xB6nnen je nach Ger\xC3\xA4t vertauscht gemeint sein.\n");
    } else o.s("\nKein Takt passt sicher zu den Zeiten.\nDarum stehen hier nur die Zeiten, keine geratenen Bits.\n");
    for (uint32_t g = 0; g < r.grN; ++g) {
        Bits b;
        b.p = bitText(seg, r, g, grow);
        if (!b.p) return false;
        letter(g, l);
        const uint32_t bits = r.gr[g].bits;
        o.f("\nPAKET %s  %lux, %lu Bit", l, (unsigned long)r.gr[g].count, (unsigned long)bits);
        if (r.gr[g].unsure) o.f(", %lu unsicher", (unsigned long)r.gr[g].unsure);
        o.s("\nBits  "); bitRows(o, b.p, bits, "      ");
        const bool cl = closing(r, bits);
        o.s("Hex   "); hexRow(o, b.p, cl ? bits - 1 : bits);
        if (cl) o.s("  (ohne letztes Bit, meist nur Schlusspuls)");
        else if (bits % 4) o.s("  (rechts mit 0 aufgef\xC3\xBCllt)");
        o.c('\n');
    }
    auto times = [&](const char *name, const Cluster *c, int k) {
        o.s(name);
        for (int i = 0; i < k; ++i) o.f("%s%lu (%lux)", i ? ", " : "", (unsigned long)c[i].us, (unsigned long)c[i].count);
        o.c('\n');
    };
    o.s("\nH\xC3\x84UFIGE ZEITEN (\xC2\xB5s)\n");
    times("an    ", r.on, r.onN);
    times("aus   ", r.off, r.offN);
    char line[200];
    rtl(line, sizeof line, m, r);
    if (line[0]) { o.s("\nF\xC3\x9CR RTL_433 (SDR-Stick am PC)\n"); o.s(line); o.c('\n'); }
    o.s("\nZEITEN (\xC2\xB5s)\n");
    uint64_t at = 0;
    size_t i = 0;
    for (uint32_t p = 0; p < r.pkN; ++p) {
        const Packet &q = r.pk[p];
        while (i < q.first) {
            if (seg[i] > 0) o.f("\nTrennpuls %lu an, %lu aus\n", (unsigned long)len(seg[i]), i + 1 < n ? (unsigned long)len(seg[i + 1]) : 0ul);
            at += len(seg[i++]);
        }
        ms(t, sizeof t, double(at));
        o.f("\nTeil %lu, ", (unsigned long)(p + 1));
        if (q.group >= 0) { letter(uint32_t(q.group), l); o.s("Paket "); o.s(l); } else o.s("ohne Bits");
        o.f(", ab %s\n    Nr       an      aus\n", t);
        for (uint32_t k = 0; k < q.n; k += 2) {
            const size_t x = q.first + k;
            o.f("%6lu %8lu", (unsigned long)(k / 2 + 1), (unsigned long)len(seg[x]));
            if (x + 1 < n) o.f(" %8lu", (unsigned long)len(seg[x + 1]));
            o.c('\n');
        }
        for (; i < q.first + q.n; ++i) at += len(seg[i]);
    }
    o.flush();
    return o.ok;
}
#include "ultra_sub_html.inc"
template<class Put> inline bool html(const int32_t *seg, size_t n, const Meta &m, const Report &r, const Key *key, Grow grow, Put put) {
    Hold<Out<Put>> hold(grow, put);
    if (!hold.o) return false;
    Out<Put> &o = *hold.o;
    char line[200];
    rtl(line, sizeof line, m, r);
    o.s(pageHead);
    o.s("<script>\nconst D={name:"); o.js(m.name); o.s(",source:"); o.js(m.source); o.s(",made:"); o.js(m.made);
    o.f(",hz:%lu,fsk:%d,dev:%lu,code:%d,codeName:", (unsigned long)m.hz, int(m.fsk), (unsigned long)m.dev, int(r.m.code));
    o.js(key ? m.protocol : codeName(r.m));
    o.f(",pair:%d,t:%.2f,bias:%.2f,pause:%.0f,rows:[", r.m.pair, double(r.m.t), double(r.m.bias), double(r.pause));
    codeRows(o, r, "\"", "\",");
    o.s("],rtl:"); o.js(key ? "" : line);
    o.s(",\ngroups:[");
    if (key) { o.s("{n:1,unsure:0,close:0,bits:\""); o.s(key->bits); o.s("\"}"); }
    else for (uint32_t g = 0; g < r.grN; ++g) {
        Bits b;
        b.p = bitText(seg, r, g, grow);
        if (!b.p) return false;
        o.f("%s{n:%lu,unsure:%lu,close:%d,bits:\"", g ? "," : "", (unsigned long)r.gr[g].count, (unsigned long)r.gr[g].unsure, int(closing(r, r.gr[g].bits)));
        o.s(b.p); o.s("\"}");
    }
    o.s("],\n// Teile: [erste Zeit, Anzahl, Paketart oder -1, Vorspann, Phase]\nparts:[");
    for (uint32_t p = 0; p < r.pkN; ++p)
        o.f("%s[%lu,%lu,%ld,%u,%u]", p ? "," : "", (unsigned long)r.pk[p].first, (unsigned long)r.pk[p].n, long(r.pk[p].group), unsigned(r.pk[p].lead), unsigned(r.pk[p].phase));
    o.s("],\n// Zeiten in \xC2\xB5s: + an, - aus\nseg:[");
    for (size_t i = 0; i < n; ++i) o.f(i ? ",%ld" : "%ld", long(seg[i]));
    o.s("]};\n</script>\n");
    o.s(pageTail);
    o.flush();
    return o.ok;
}
}
