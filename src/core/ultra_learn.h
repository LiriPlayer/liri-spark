// FB6 (1.1.2027): which part of a learned press becomes the key file. Pure C++, also in the PC test.
// The press itself can last seconds and starts in the middle of a frame: a file with all of it would dim a lamp
// far too long with one tap. So: whole frames, the cut one at the start left out, about 0.6 s. Holding repeats.
#pragma once
#include <stdint.h>
namespace UltraLearn {
struct Trim {
    static constexpr uint32_t gap = 4000, enough = 600000;   // µs: pause between two frames; length of a tap
    uint32_t at = 0, pulses = 0, frames = 0, p0 = 0, p1 = 0, g0 = 0, last = UINT32_MAX;
    uint64_t t = 0;
    void add(bool on, uint64_t us) {
        if (on) ++pulses;
        else if (us >= gap) {
            ++frames;
            if (frames == 1) { p0 = pulses; g0 = at; }
            if (frames == 2) p1 = pulses;
            if (frames >= 3 && last == UINT32_MAX && t >= enough) last = at;
            pulses = 0;
        }
        t += us; ++at;
    }
    uint32_t first() const { return frames >= 3 && p0 < p1 ? g0 + 1 : 0; }
    bool use(uint32_t i) const { return i >= first() && i <= last; }
};
} // namespace UltraLearn
