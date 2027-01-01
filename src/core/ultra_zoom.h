#pragma once
// 25.12.2026 (E8): zoom steps of the signal view. Pure, tested on the PC (vorbereitung/liri-spark/E8-zoom).
#include <stdint.h>
// Next length after a tap: the largest of 1/2, 1/4, 1/8, 1/16 of the whole and then the detail view that is
// clearly (10 %) smaller than now; steps below «least» are skipped; after the last one the whole again.
inline uint64_t ultraZoomNext(uint64_t span, uint64_t total, uint64_t least, uint64_t detail) {
    for (uint64_t d = 2; d <= 16; d *= 2) {
        const uint64_t s = total / d;
        if (s >= least && s * 10 <= span * 9) return s;
    }
    if (detail >= least && detail * 10 <= total / 16 * 9 && detail * 10 <= span * 9) return detail;
    return total;
}
// 25.12.2026 (E9): two-finger zoom that survives dropouts. Fingers close together melt into one point for a
// moment; the last distance is kept for kHold ms, so nothing of the gesture is lost. Later = fingers were
// lifted and set down again: start from the new distance, no jump.
struct UltraPinch {
    static constexpr uint32_t kHold = 200;
    static constexpr float kLeast = 12.f; // px, same floor as the signal view
    float last = 0;
    uint32_t goneAt = 0;
    bool gone = false;
    uint16_t held = 0; // dropouts bridged in this gesture
    bool begins(uint32_t at) const { return last <= 0 || (gone && at - goneAt > kHold); }
    float step(float dist, uint32_t at) { // factor for the zoom, 1 at the start
        if (!(dist > kLeast)) dist = kLeast;
        const bool fresh = begins(at);
        if (fresh) held = 0;
        else if (gone) ++held;
        const float f = fresh ? 1.f : dist / last;
        last = dist; gone = false;
        return f;
    }
    void lost(uint32_t at) { if (last > 0 && !gone) { gone = true; goneAt = at; } }
};
