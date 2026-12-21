#pragma once
// liri18: turn a Flipper RAW .sub (OOK preset) into an on/off timing plan for the SX1262.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. No radio access here.
// Only EU 868.0-868.6 MHz (1 % duty cycle band, 25 mW ERP); the shared TX budget enforces time.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "ultra_sub_file.h"

namespace UltraSubRaw {
constexpr uint32_t minHz = 868050000, maxHz = 868550000;   // 50 kHz margin to the band edges
constexpr uint32_t maxOnUs = 100000, maxOffUs = 2000000, maxSpanUs = 10000000;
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
    uint32_t spanUs = 0, onUs = 0, pulses = 0, shortest = UINT32_MAX, shortCount = 0;
};

inline bool readInt(const uint8_t *&p, const uint8_t *end, int32_t &v) {
    bool neg = false;
    if (p < end && (*p == '-' || *p == '+')) { neg = *p == '-'; ++p; }
    if (p == end || *p < '0' || *p > '9') return false;
    uint32_t x = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        x = x * 10 + uint32_t(*p - '0');
        if (x > 100000000u) return false;
        ++p;
    }
    v = neg ? -int32_t(x) : int32_t(x);
    return true;
}

// info must come from UltraSub::inspect on the same bytes (header already validated).
inline const char *build(const uint8_t *b, size_t n, const UltraSub::Summary &info, Plan &p) {
    p.n = 0; p.spanUs = p.onUs = p.pulses = p.shortCount = 0; p.shortest = UINT32_MAX;
    if (!info.raw) return "Nur RAW sendbar";
    if (kind(info.preset) != Ook) return "Nur OOK-Preset";
    if (info.hz < minHz || info.hz > maxHz) return "Nur 868,0-868,6 MHz";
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
            if (!p.n && v < 0) continue;                       // leading silence
            if (p.n && ((p.seg[p.n-1] > 0) == (v > 0))) {      // same level: merge
                const int64_t s = int64_t(p.seg[p.n-1]) + v;
                if (s > 100000000 || s < -100000000) return "RAW-Wert ungueltig";
                p.seg[p.n-1] = int32_t(s);
                continue;
            }
            if (p.n == p.cap) return "Zu viele Impulse";
            p.seg[p.n++] = v;
        }
    }
    while (p.n && p.seg[p.n-1] < 0) --p.n;                    // trailing silence
    if (!p.n) return "Keine Impulse";
    uint64_t span = 0;
    for (size_t k = 0; k < p.n; ++k) {
        const int32_t v = p.seg[k];
        const uint32_t d = v > 0 ? uint32_t(v) : uint32_t(-int64_t(v));
        if (v > 0) {
            if (d > maxOnUs) return "Traeger zu lang";
            p.onUs += d; ++p.pulses;
        } else if (d > maxOffUs) return "Pause zu lang";
        if (d < p.shortest) p.shortest = d;
        if (d < shortUs) ++p.shortCount;
        span += d;
        if (span > maxSpanUs) return "Laenger als 10 s";
    }
    p.spanUs = uint32_t(span);
    return nullptr;
}
}
