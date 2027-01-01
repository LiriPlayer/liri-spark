#pragma once
// «Weiterschauen» (F6, 26.12.2026): where a film was left. Logic only, no Arduino: PC test in
// vorbereitung/liri-spark/medien/film/test_resume.cpp. Storage: NVS, see ultra_video.inc.
#include <stdint.h>
#include <string.h>

namespace UltraResume {
constexpr uint32_t kMinFilm = 5 * 60000; // shorter videos always start at the beginning
constexpr uint32_t kHead = 30000;        // the first 30 s never replace a remembered place
constexpr uint32_t kTail = 60000;        // the last minute counts as seen: next time from the beginning
constexpr uint32_t kBack = 5000;         // go on a little earlier
constexpr uint32_t kEvery = 60000;       // while playing (an empty battery costs at most this much)
constexpr uint32_t kOffer = 60000;       // how long «Von vorne» stays in the controls
constexpr uint32_t kSkip = UINT32_MAX;
constexpr int kMax = 32;                 // films, the oldest one drops out

struct Entry { uint32_t id, ms; };
struct List {
    Entry e[kMax]; // newest first
    int n = 0;
    uint32_t find(uint32_t id) const {
        for (int i = 0; i < n; ++i) if (e[i].id == id) return e[i].ms;
        return 0;
    }
    // ms 0 = forget. false = nothing to write
    bool put(uint32_t id, uint32_t ms) {
        int at = 0;
        while (at < n && e[at].id != id) at++;
        const bool known = at < n;
        if (!ms) {
            if (!known) return false;
            memmove(e + at, e + at + 1, (size_t)(n - at - 1) * sizeof(Entry));
            n--;
            return true;
        }
        if (known && !at && e[0].ms == ms) return false;
        if (!known) { if (n < kMax) n++; at = n - 1; }
        memmove(e + 1, e, (size_t)at * sizeof(Entry));
        e[0] = {id, ms};
        return true;
    }
};
// the content, not the name: a renamed or moved film is still the same one. 0 = do not remember
template <typename A> uint32_t idOf(const A &a, uint32_t durMs) {
    if (durMs < kMinFilm || !a.frames) return 0;
    uint32_t h = 2166136261u;
    auto add = [&](uint32_t v) { for (int i = 0; i < 4; ++i) { h = (h ^ (v & 255)) * 16777619u; v >>= 8; } };
    add(a.frames); add(a.usPerFrame); add(a.w); add(a.h);
    for (uint32_t i = 0; i < 64; ++i) add(a.len[(uint64_t)i * a.frames / 64]);
    return h ? h : 1;
}
// what to store for a position: kSkip = leave the old entry, 0 = forget
inline uint32_t keep(uint32_t ms, uint32_t durMs) {
    if (ms < kHead) return kSkip;
    return durMs - (ms < durMs ? ms : durMs) < kTail ? 0 : ms;
}
inline uint32_t startAt(uint32_t ms, uint32_t durMs) { return ms > kBack && ms < durMs ? ms - kBack : 0; }
} // namespace UltraResume
