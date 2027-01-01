// Which way is up: acceleration -> rotation of the picture (26.12.2026, films turn with the arm).
// Axes of the BHI260 on this board, seen from the front in portrait: x right, y up, z out of the glass
// (rest = +1 g away from the ground). Free of Arduino types: PC test medien/f7/test_tilt.cpp.
// Flat on the table, shaking or half way between two positions: the picture stays as it is.
#pragma once
#include <math.h>
#include <stdint.h>
namespace UltraTilt {
constexpr uint32_t kHold = 350;       // ms the new position has to last
struct Sense {
    float x = 0, y = 0, z = 0;
    bool any = false;
    int cand = -1;
    uint32_t since = 0;
    void reset() { any = false; cand = -1; }
    void feed(int ax, int ay, int az) { // 25 per second, smoothed over ~0.15 s
        const float k = any ? 0.25f : 1.f;
        x += k * (ax - x); y += k * (ay - y); z += k * (az - z);
        any = true;
    }
    // rotation that fits (0 right edge up, 2 left edge up, 3 portrait, 1 upside down), -1 = not clear
    int raw() const {
        const float p = x * x + y * y, g = p + z * z;
        if (!any || g < 4096.f * 4096 * 0.36f || g > 4096.f * 4096 * 2.25f) return -1; // free fall, jolt
        if (p < 0.13f * g) return -1;             // flatter than about 21 degrees
        const float d = atan2f(x, y) * 57.29578f; // 0 = top edge up, 90 = right edge up
        if (fabsf(d) < 40) return 3;
        if (fabsf(d - 90) < 40) return 0;
        if (fabsf(d + 90) < 40) return 2;
        if (fabsf(d) > 140) return 1;
        return -1;
    }
    // new rotation once it has lasted, else `now`; upside down only if the watch is set that way
    int decide(uint32_t ms, int now, bool upside) {
        const int r = raw();
        if (r < 0 || r == now || (r == 1 && !upside)) { cand = -1; return now; }
        if (r != cand) { cand = r; since = ms; return now; }
        if (ms - since < kHold) return now;
        cand = -1;
        return r;
    }
};
} // namespace UltraTilt
