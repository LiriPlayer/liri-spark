#pragma once
// liri18: turn a Flipper RAW .sub (OOK preset) into an on/off timing plan for the SX1262.
// 25.12.2026: FSK presets are sent as two tones ("+" = upper, "-" = lower), see UltraSubTx::play.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. No radio access here.
// Sending only in 868.0-868.6 and 433.05-434.79 MHz (txAllowed); receiving is not limited.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "ultra_sub_file.h"

namespace UltraSubRaw {
// Empfangen/Messen/Anzeigen: ganzes Band.
constexpr uint32_t minHz = 150000000, maxHz = 960000000;   // 150-960 MHz (alle)
// Short range device bands in CH/EU (BAKOM RIR1008-05 and -06), 50 kHz margin to the band edges. dev = FSK deviation.
inline bool txAllowed(uint32_t hz, uint32_t dev = 0) {
    if (hz > maxHz || dev > 200000) return false;
    const uint32_t lo = hz - dev, hi = hz + dev;
    return (lo >= 433100000 && hi <= 434740000) || (lo >= 868050000 && hi <= 868550000);
}
constexpr uint32_t toneOffUs = 20000;                      // FSK: shorter pauses keep the carrier on
constexpr uint32_t shortUs = 100;                           // pulses below this are counted (timing risk)

enum Kind { Ook, Fsk, Other };
inline Kind kind(const char *preset) {
    if (strstr(preset, "Ook") || strstr(preset, "OOK")) return Ook;
    if (strstr(preset, "FSK") || strstr(preset, "Fsk")) return Fsk;
    return Other;
}

// seg[i] > 0: carrier on for seg[i] µs, seg[i] < 0: off. Alternating, starts and ends with "on".
struct Plan {
    int32_t *seg = nullptr;
    size_t cap = 0, n = 0;
    Kind mod = Ook;
    uint32_t dev = 0;                    // FSK deviation in Hz, 0 = on/off
    int32_t first = 0;                   // not 0: length of seg[0] when a send starts inside a pulse
    uint64_t spanUs = 0;                 // may exceed 71 min (32 bit)
    uint32_t onUs = 0, pulses = 0, shortest = UINT32_MAX, shortCount = 0;
};

// Time the carrier is on, for the duty cycle. FSK keeps it on in short pauses as well.
inline uint32_t carrierUs(const Plan &p) {
    uint64_t t = 0;
    for (size_t k = 0; k < p.n; ++k) {
        const int32_t v = !k && p.first ? p.first : p.seg[k];
        if (v > 0) t += uint32_t(v);
        else if (p.dev && uint32_t(-int64_t(v)) < toneOffUs) t += uint32_t(-int64_t(v));
    }
    return t > UINT32_MAX ? UINT32_MAX : uint32_t(t);
}

// Adds one signed-µs value to the plan: leading silence is dropped, a value of the same level is
// merged into the previous segment. One place for RAW files and for encoded protocol files.
inline const char *append(Plan &p, int32_t v) {
    if (!v) return "RAW-Wert ungueltig";
    if (!p.n && v < 0) return nullptr;                     // leading silence
    if (p.n && ((p.seg[p.n-1] > 0) == (v > 0))) {          // same level: merge
        const int64_t s = int64_t(p.seg[p.n-1]) + v;
        if (s <= 2000000000 && s >= -2000000000) { p.seg[p.n-1] = int32_t(s); return nullptr; }
    }                                                      // else: own segment, same level goes on
    if (p.n == p.cap) return "Zu viele Impulse";
    p.seg[p.n++] = v;
    return nullptr;
}

inline bool readInt(const uint8_t *&p, const uint8_t *end, int32_t &v) {
    bool neg = false;
    if (p < end && (*p == '-' || *p == '+')) { neg = *p == '-'; ++p; }
    if (p == end || *p < '0' || *p > '9') return false;
    uint64_t x = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        x = x * 10 + uint32_t(*p - '0');
        if (x > 2000000000u) return false;
        ++p;
    }
    v = neg ? -int32_t(x) : int32_t(x);
    return true;
}

// Upper bound for the number of values: each one follows a blank, a tab or the field colon.
inline size_t room(const uint8_t *b, size_t n) {
    size_t k = 8;
    for (size_t i = 0; i < n; ++i) k += b[i] == ' ' || b[i] == '\t' || b[i] == ':';
    return k;
}

// trailing silence off, totals
inline const char *finish(Plan &p) {
    while (p.n && p.seg[p.n-1] < 0) --p.n;                    // trailing silence
    if (!p.n) return "Keine Impulse";
    uint64_t span = 0;
    for (size_t k = 0; k < p.n; ++k) {
        const int32_t v = p.seg[k];
        const uint32_t d = v > 0 ? uint32_t(v) : uint32_t(-int64_t(v));
        if (v > 0) {
            p.onUs = p.onUs > UINT32_MAX - d ? UINT32_MAX : p.onUs + d; ++p.pulses;
        }
        if (d < p.shortest) p.shortest = d;
        if (d < shortUs) ++p.shortCount;
        span += d;
    }
    p.spanUs = span;
    return nullptr;
}

// info must come from UltraSub::inspect on the same bytes (header already validated).
inline const char *build(const uint8_t *b, size_t n, const UltraSub::Summary &info, Plan &p) {
    p.n = 0; p.spanUs = 0; p.onUs = p.pulses = p.shortCount = 0; p.shortest = UINT32_MAX;
    if (!info.raw) return "Nur RAW sendbar";
    p.dev = info.dev; p.mod = p.dev ? Fsk : kind(info.preset);
    if (!p.seg || !p.cap) return "Kein Speicher";
    static const char key[] = "RAW_Data:";
    const size_t klen = sizeof(key) - 1;
    for (size_t i = 0; i < n;) {
        size_t first = i;
        while (i < n && b[i] != '\n') ++i;
        const uint8_t *end = b + i;
        if (i < n) ++i;
        if (size_t(end - (b + first)) < klen || memcmp(b + first, key, klen)) continue;
        const uint8_t *q = b + first + klen;
        for (;;) {
            while (q < end && (*q == ' ' || *q == '\t' || *q == '\r')) ++q;
            if (q >= end) break;
            int32_t v;
            if (!readInt(q, end, v) || !v) return "RAW-Wert ungueltig";
            if (q < end && *q != ' ' && *q != '\t' && *q != '\r') return "RAW-Wert ungueltig";
            if (const char *e = append(p, v)) return e;
        }
    }
    return finish(p);
}

// Reads a RAW file in pieces: header first (same checks as inspect), then only the numbers.
struct Stream {
    Plan &p; size_t size; void *(*grow)(void *, size_t);
    UltraSub::Summary meta;
    char head[4096]; size_t hn = 0; bool body = false;
    char key[12]; size_t kn = 0; int st = 0;     // st 0 = line start / name, 1 = values, 2 = skip the line
    bool neg = false, digits = false; uint64_t num = 0; size_t used = 0;
    Stream(Plan &plan, size_t n, void *(*g)(void *, size_t)) : p(plan), size(n), grow(g) {}
    const char *value() {
        if (!digits) return neg ? "RAW-Wert ungueltig" : nullptr;
        int32_t v = neg ? -int32_t(num) : int32_t(num);
        neg = digits = false; num = 0;
        if (!v) return "RAW-Wert ungueltig";
        if (!p.n && v < 0) return nullptr;
        if (p.n && ((p.seg[p.n-1] > 0) == (v > 0))) {
            const int64_t s = int64_t(p.seg[p.n-1]) + v;
            if (s <= 2000000000 && s >= -2000000000) { p.seg[p.n-1] = int32_t(s); return nullptr; }
        }
        if (p.n == p.cap) {                                    // expected from the bytes per value so far
            size_t want = p.n < 4096 ? size / 5 : size_t(double(size) * p.n / (used ? used : 1) * 1.02) + 4096;
            if (want < p.n + 4096) want = p.n + 4096;
            void *q = grow(p.seg, want * sizeof(int32_t));
            if (!q && want > p.n + 65536) { want = p.n + 65536; q = grow(p.seg, want * sizeof(int32_t)); }
            if (!q) return "RAM fehlt";
            p.seg = static_cast<int32_t *>(q); p.cap = want;
        }
        p.seg[p.n++] = v;
        return nullptr;
    }
    const char *feed(const uint8_t *b, size_t n, bool last) {
        for (size_t i = 0; i < n; ++i, ++used) {
            const char c = char(b[i]);
            if (!body && hn < sizeof head - 16) head[hn++] = c;
            if (c == '\n') { if (st == 1) if (const char *e = value()) return e; st = 0; kn = 0; continue; }
            if (st == 0) {
                if (kn < sizeof key) key[kn++] = c;
                if (c != ':') continue;
                st = kn == 9 && !memcmp(key, "RAW_Data:", 9) ? 1 : 2;
                if (st == 1 && !body) {
                    if (hn >= sizeof head - 16) return "Kopf zu lang";
                    body = true; memcpy(head + hn, " 1\n", 3); hn += 3;
                    if (const char *e = UltraSub::inspect(reinterpret_cast<const uint8_t *>(head), hn, meta)) return e;
                    if (!meta.raw) return "Nur RAW sendbar";
                    p.n = 0; p.dev = meta.dev; p.mod = p.dev ? Fsk : kind(meta.preset);
                    p.spanUs = 0; p.onUs = p.pulses = p.shortCount = 0; p.shortest = UINT32_MAX;
                }
                continue;
            }
            if (st == 2) continue;
            if (c == ' ' || c == '\t' || c == '\r') { if (const char *e = value()) return e; }
            else if ((c == '-' || c == '+') && !digits && !neg) neg = c == '-';
            else if (c >= '0' && c <= '9') { num = num * 10 + unsigned(c - '0'); digits = true; if (num > 2000000000u) return "RAW-Wert ungueltig"; }
            else return "RAW-Wert ungueltig";
        }
        if (!last) return nullptr;
        if (st == 1) if (const char *e = value()) return e;
        if (!body) return "Kopf unvollstaendig";
        return finish(p);
    }
};
}
