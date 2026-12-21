// liri18-ooksub · .ook (LSOK v1) → Flipper RAW .sub text. Pure C++ (no Arduino), identical on the
// watch and in the PC tests. Writes text into a caller buffer only; no SD, no radio.
// Only complete pulses are used: segments cut by the capture edge or a measurement gap are left
// out. With gaps the gap-free part with the most complete pulses is taken (never bridged).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "ultra_ook.h"

namespace UltraOokSub {
using UltraOok::Seg;
constexpr unsigned perLine = 512;   // values per RAW_Data line (Flipper style)
constexpr uint8_t cut = UltraOok::TruncStart|UltraOok::TruncEnd|UltraOok::GapBefore|UltraOok::GapAfter;

struct Info {
    uint32_t first = 0, last = 0;    // segment range written (inclusive)
    uint32_t pulses = 0, total = 0;  // complete pulses written / in the whole file
    uint32_t parts = 0;              // gap-free parts that contain complete pulses
    size_t len = 0;                  // text length without terminator
};

static inline bool full(const Seg &s) { return s.state != UltraOok::Gap && !(s.flags & cut) && s.dur; }

// Text size needed for n segments (upper bound).
static inline size_t room(uint32_t n) { return 200 + size_t(n) * 12 + (n / perLine + 1) * 12; }

// Picks the gap-free part with the most complete ON pulses and writes the .sub text.
static const char *convert(const Seg *s, uint32_t n, uint32_t hz, char *out, size_t cap, Info &info) {
    info = Info{};
    if ((!s && n) || !out || !cap) return "Kein Speicher";
    if (!hz) return "Frequenz fehlt";
    uint32_t bestA = 0, bestB = 0, bestP = 0;
    for (uint32_t i = 0; i < n;) {
        uint32_t j = i;
        while (j < n && s[j].state != UltraOok::Gap) ++j;      // part = [i, j)
        uint32_t a = UINT32_MAX, b = 0, p = 0;
        for (uint32_t k = i; k < j; ++k)
            if (s[k].state == UltraOok::On && full(s[k])) { if (a == UINT32_MAX) a = k; b = k; ++p; }
        if (p) {
            ++info.parts; info.total += p;
            if (p > bestP) { bestP = p; bestA = a; bestB = b; }
        }
        i = j + 1;
    }
    if (!bestP) return "Keine ganzen Impulse";
    for (uint32_t k = bestA; k <= bestB; ++k) if (!full(s[k])) return "Segment unvollständig";
    size_t len = 0;
    auto put = [&](const char *fmt, long v, const char *str) {
        if (len >= cap) return false;
        const int w = str ? snprintf(out + len, cap - len, fmt, str) : snprintf(out + len, cap - len, fmt, v);
        if (w < 0 || size_t(w) >= cap - len) { len = cap; return false; }
        len += size_t(w); return true;
    };
    bool ok = put("%s", 0, "Filetype: Flipper SubGhz RAW File\nVersion: 1\n") &&
              put("Frequency: %ld\n", long(hz), nullptr) &&
              put("%s", 0, "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n");
    unsigned onLine = 0;
    for (uint32_t k = bestA; ok && k <= bestB; ++k) {
        if (!onLine) ok = put("%s", 0, "RAW_Data:");
        const long v = s[k].state == UltraOok::On ? long(s[k].dur) : -long(s[k].dur);
        ok = ok && put(" %ld", v, nullptr);
        if (++onLine == perLine || k == bestB) { ok = ok && put("%s", 0, "\n"); onLine = 0; }
    }
    if (!ok) return "Text zu lang";
    info.first = bestA; info.last = bestB; info.pulses = bestP; info.len = len;
    return nullptr;
}
} // namespace UltraOokSub
