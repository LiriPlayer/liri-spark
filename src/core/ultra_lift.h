// Raise to look (27.12.2026 N8). Pure C++, PC test N27-nacht/test_lift.cpp.
// Axes seen from the front in portrait: x right (along the forearm), y up (12 o'clock), z out of the glass;
// rest = +1 g away from the ground. Arm hanging: |x| ~ 1 g. Looking at the watch: x small, z and/or y up.
// The old rule used z*z only: a steep viewing pose counted as "arm down", so raising did nothing and the
// flat moment while lowering the arm switched the display on.
#pragma once
namespace UltraLift {
struct Gesture {
    int side = 0, view = 0;
    bool armed = false;
    // portrait = false (watch used in landscape): x is not along the view there, keep the old rule.
    bool sample(int ix, int iy, int iz, bool portrait = true) {
        const float x = float(ix), y = float(iy), z = float(iz), total = x * x + y * y + z * z;
        if (total < 10000) { side = view = 0; return false; }
        bool down, look;
        if (portrait) {
            // down: forearm steeper than ~45 degrees, or the glass turned away from the face
            down = x * x > 0.50f * total || (z < 0 && z * z > 0.12f * total) || (y < 0 && y * y > 0.35f * total);
            // look: forearm within ~30 degrees of level, glass up or leaning towards the face (up to ~80 degrees)
            look = x * x < 0.25f * total && z > 0 && z * z > 0.03f * total && (y > 0 || y * y < 0.12f * total);
        } else {
            down = z * z < 0.22f * total;
            look = z * z >= 0.46f * total;
        }
        if (down) { if (side < 4 && ++side == 4) armed = true; } else side = 0;
        if (!armed || !look) { view = 0; return false; }
        if (++view < 3) return false;
        armed = false; view = 0;
        return true;
    }
};
} // namespace UltraLift
