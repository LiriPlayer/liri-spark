// 31.12.2026 · Finger logic of the on-screen keyboard, independent of its look. Pure C++ (PC test kb_touch_test.cpp).
// Feed it the raw finger events (ultraRawPop). A key is typed on release, so the finger can still slide to the
// right one; gaps and edges count for the nearest key; a second finger types the first key at once.
// Ausfall: Finger weit neben allen Tasten -> nichts wird getippt.
#pragma once
#include <stdint.h>
namespace UltraKb {
struct Key { int16_t x, y, w, h; };
class Touch {
public:
    static constexpr int kSlop = 24;   // px outside every key that still count for the nearest one
    static constexpr int kStick = 6;   // px a finger must be nearer to another key before the key changes
    Touch(const Key *keys, int count) : k(keys), n(count) {}
    int lit() const { return key; }    // key under the finger now, -1 = none
    // returns the key to type, -1 = none
    int feed(int fingers, const int16_t *x, const int16_t *y) {
        int out = -1;
        if (fingers <= 0) { out = key; reset(); return out; }
        if (fingers >= 2 && was < 2) {              // second finger lands: first key counts now
            const int i = was == 1 ? 1 - nearer(x, y) : 1;
            out = key;
            begin(x[i], y[i]);
        } else if (fingers >= 2) { const int i = nearer(x, y); move(x[i], y[i]); }
        else if (was >= 2) {                        // one of two lifted
            if (dist2(x[0], y[0]) <= kSame * kSame) move(x[0], y[0]);
            else { out = key; key = -1; spent = true; }   // the other finger was typed already
        } else if (!was) begin(x[0], y[0]);
        else if (!spent) move(x[0], y[0]);
        was = fingers > 2 ? 2 : fingers;
        return out;
    }
    void reset() { key = -1; was = 0; spent = false; }
private:
    static constexpr int kSame = 40;
    const Key *k;
    int n, key = -1, was = 0, lx = 0, ly = 0;
    bool spent = false;
    int32_t dist2(int x, int y) const { return int32_t(x - lx) * (x - lx) + int32_t(y - ly) * (y - ly); }
    int nearer(const int16_t *x, const int16_t *y) const { return dist2(x[1], y[1]) < dist2(x[0], y[0]); }
    static int32_t gap2(const Key &b, int x, int y) {
        const int dx = x < b.x ? b.x - x : x >= b.x + b.w ? x - b.x - b.w + 1 : 0;
        const int dy = y < b.y ? b.y - y : y >= b.y + b.h ? y - b.y - b.h + 1 : 0;
        return int32_t(dx) * dx + int32_t(dy) * dy;
    }
    int at(int x, int y) const {
        int best = -1; int32_t d = kSlop * kSlop + 1;
        for (int i = 0; i < n; ++i) { const int32_t g = gap2(k[i], x, y); if (g < d) { d = g; best = i; } }
        return best;
    }
    void begin(int x, int y) { lx = x; ly = y; key = at(x, y); spent = false; }
    void move(int x, int y) {
        lx = x; ly = y;
        const int to = at(x, y);
        if (to == key) return;
        if (key >= 0 && to >= 0 && gap2(k[key], x, y) < kStick * kStick) return;   // jitter on the border
        key = to;
    }
};
} // namespace UltraKb
