#pragma once
// Controls over a running video without a full picture in PSRAM (25.12.2026, video V1).
// UltraOv draws black and white with coverage only, so any stack of its shapes is
//   pixel = picture * keep / 255 + white
// Two bytes per pixel, drawn once; every video stripe is mixed with it on its way to the panel.
// Free of Arduino types (PC test medien/f1/test_veil.cpp).
// Ausfall: no memory -> begin() false, the player falls back to the full picture path.
// The layer lies like the panel (portrait of the watch); put() and clear() take turned coordinates.
#include <stdint.h>
#include <string.h>
#include "ultra_scale.h"

#if defined(__XTENSA__)
#pragma GCC push_options
#pragma GCC optimize("O3", "no-tree-loop-distribute-patterns")
#endif
namespace UltraVeil {
struct Veil {
    uint8_t *px = nullptr;          // keep, white per pixel
    uint32_t *used = nullptr;       // per panel row: bit n = something drawn in pixels 16 n .. 16 n + 15, behind px
    int W = 0, H = 0;               // panel
    UltraScale::Turn turn;          // how the picture lies on it
    bool on = false;
};
inline Veil v;
// bits of the 16 pixel blocks touched by [x, x + w)
inline uint32_t blocks(int x, int w) { const int a = x >> 4, b = (x + w - 1) >> 4; return (0xFFFFFFFFu >> (31 - (b - a))) << a; }
// rows [y0, y1) of the turned picture
inline void clear(int y0, int y1) {
    if (!v.px) return;
    const bool side = v.turn.k & 1;
    const int rows = side ? v.W : v.H;
    if (y0 < 0) y0 = 0;
    if (y1 > rows) y1 = rows;
    if (y0 >= y1) return;
    const auto w = v.turn.win(0, y0, side ? v.H : v.W, y1 - y0);
    for (int y = w.y; y < w.y + w.h; ++y)
        for (uint32_t m = v.used[y] & blocks(w.x, w.w); m; m &= m - 1) {
            const int n = __builtin_ctz(m), a = n * 16 > w.x ? n * 16 : w.x, b = n * 16 + 16 < w.x + w.w ? n * 16 + 16 : w.x + w.w;
            uint8_t *p = v.px + ((size_t)y * v.W + a) * 2;
            for (int x = a; x < b; ++x, p += 2) { p[0] = 255; p[1] = 0; }
            if (b - a == 16 || (a == n * 16 && b == v.W)) v.used[y] &= ~(1u << n); // only partly cleared: may still hold something
        }
}
inline size_t bytes(int W, int H) { return (size_t)W * H * 2 + (size_t)H * 4 + 4; } // panel size, portrait (one word per panel row); W up to 512
inline void attach(uint8_t *mem, int W, int H, int k = 0) { // panel size, mem: bytes(W, H) or nullptr
    v.px = mem; v.W = W; v.H = H; v.on = false;
    v.turn = UltraScale::Turn{k, W, H};
    if (!mem) { v.used = nullptr; return; }
    v.used = (uint32_t *)(mem + (((size_t)W * H * 2 + 3) & ~(size_t)3));
    for (size_t i = 0, n = (size_t)W * H; i < n; ++i) { mem[i * 2] = 255; mem[i * 2 + 1] = 0; }
    memset(v.used, 0, (size_t)H * 4);
}
inline void put(int lx, int ly, uint16_t ink, int a) {
    int x, y;
    v.turn.at(lx, ly, x, y);
    if (x < 0 || y < 0 || x >= v.W || y >= v.H || a <= 0) return;
    if (a > 255) a = 255;
    uint8_t *p = v.px + ((size_t)y * v.W + x) * 2;
    p[0] = (uint8_t)((p[0] * (255 - a) + 127) / 255);
    p[1] = (uint8_t)((p[1] * (255 - a) + (ink ? 255 * a : 0) + 127) / 255);
    v.used[y] |= 1u << (x >> 4);
}
// w x h stripe whose first pixel is (x0, y0) on the panel; px = big-endian RGB565
inline void mix(uint16_t *px, int x0, int y0, int w, int h) {
    if (!v.on || !v.px) return;
    const uint32_t sel = blocks(x0, w);
    for (int r = 0; r < h; ++r) {
        const int y = y0 + r;
        if (y < 0 || y >= v.H) continue;
        for (uint32_t m = v.used[y] & sel; m; m &= m - 1) {
        const int n = __builtin_ctz(m), a = n * 16 > x0 ? n * 16 : x0, e = n * 16 + 16 < x0 + w ? n * 16 + 16 : x0 + w;
        const uint8_t *q = v.px + ((size_t)y * v.W + a) * 2;
        uint16_t *d = px + (size_t)r * w + (a - x0);
        for (int x = a; x < e; ++x, q += 2, ++d) {
            const uint32_t k = (q[0] + 4u) >> 3; // 32 steps: all three channels with one multiplication
            uint32_t wh = (q[1] + 4u) >> 3;
            if (k == 32) continue;
            if (wh > 32 - k) wh = 32 - k;
            const uint32_t c = UltraScale::spread(UltraScale::swap16(*d));
            *d = UltraScale::swap16(UltraScale::pack(((c * k + 0x07E0F81Fu * wh + 0x02008010u) >> 5) & 0x07E0F81Fu));
        }
        }
    }
}
} // namespace UltraVeil
#if defined(__XTENSA__)
#pragma GCC pop_options
#endif
