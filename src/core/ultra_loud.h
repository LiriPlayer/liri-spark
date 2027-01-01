// Louder than the file (26.12.2026): gain above 100 % with a limiter that looks one block ahead.
// Quiet scenes get the full gain, loud ones only as much as fits; nothing is clipped, the gain moves in
// straight lines from block to block. Free of Arduino types: PC test medien/f7/test_loud.cpp.
// Ausfall: next block not there yet (card slow) -> it counts as silent; a peak in it is cut off at full scale.
#pragma once
#include <stdint.h>
namespace UltraLoud {
constexpr int kMax = 200;             // volume in %: 100 = as recorded, 200 = +12 dB
constexpr float kTop = 32000.f;       // highest sample after the limiter
// volume -> wanted gain: square law up to 100 % (even steps for the ear), then 0.12 dB per percent
inline float gainOf(int v) {
    if (v <= 0) return 0;
    if (v <= 100) return v * v / 10000.f;
    if (v > kMax) v = kMax;
    float g = 1;
    for (int i = 100; i < v; ++i) g *= 1.0139114f; // 10^(0.12 / 20)
    return g;
}
struct Limiter {
    float at = 1;                     // factor at the start of the next block
    void reset() { at = 1; }
    static float need(int peak, float gain) { const float p = peak * gain; return p > kTop ? kTop / p : 1; }
    // factors at the start and the end of this block; peaks: largest |sample| of this block and the next
    void block(int peak, int next, float gain, float &from, float &to) {
        const float a = need(peak, gain), b = need(next, gain);
        from = at < a ? at : a;       // only after a gap or a new volume is `at` above `a`
        to = from * 1.05f;            // recovers 12 dB in about 0.3 s
        if (to > 1) to = 1;
        if (to > a) to = a;
        if (to > b) to = b;
        at = to;
    }
};
inline int16_t clip(float v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
} // namespace UltraLoud
