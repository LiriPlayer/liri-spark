#pragma once
// 24.12.2026 (N1/N2/N4): Bedienelemente über Bild, Video und Ausschnitt – ein Weg für alle drei.
// Alles wird in einen Vollbild-Puffer (PSRAM, natives RGB565) gemalt und in einem Stück gezeigt.
// Ursache N1: ✕ und Zähler lagen bei x 14..44 / y 8, das Panel hat dort eine grosse runde Ecke
// (Code nahm Radius 40 an) -> auf dem Gerät unsichtbar, im Screenshot sichtbar. Jetzt Radius 124
// (konservativ, ui3-Schätzung 128).
// S13 (24.12.2026): feste Masse nach Codex-Abnahme S12 (vorbereitung/liri-spark/medien/s12/abnahme):
// obere Reihe y 16, 48 hoch, x 64, Grund Schwarz 60 %, Akzentflächen mit Kontrastwahl nach sRGB.
// Included by ultra_pics.cpp before ultra_photo.inc.
#include "ultra_menu_ui.h"
#include "ultra_menu_state.h"
#include "ultra_raw.h"
#include "ultra_text.h"
#include "ultra_veil.h"
#include <math.h>
#include <atomic>
extern bool ultraMenuRest();
extern void ultraHapticTick();
extern bool ultraViewNoDelete; // ultra_media.inc

namespace UltraOv {
constexpr int kTop = 16;       // distance of the top row to the edge
constexpr int kBtn = 48;       // height of buttons / counter
constexpr int kSideX = 64;     // left pill and X keep this distance to the side (round panel corner)
constexpr int kDark = 153;     // backing opacity (of 255) = 60 %
// Inter: 20/550 controls, 24/600 titles, 22/550 tiles upright, 19/450 reading, 21/550 values, 16/600 «10 s»
constexpr int kFont = 8, kFontTitle = 3, kFontTile = 6, kFontRead = 2, kFontValue = 1, kFontSmall = 10;

struct Box { int x = 0, y = 0, w = 0, h = 0; bool hit(int px, int py, int m = 0) const { return px >= x - m && py >= y - m && px < x + w + m && py < y + h + m; } };
struct Surface { uint16_t *px = nullptr; int W = 0, H = 0; };
inline Surface s;
// FF16: a tool may give up a picture half way (the finder: a signal is there). Only drawing of that task stops.
inline volatile bool *stopDraw = nullptr;
inline TaskHandle_t stopTask = nullptr;
inline std::atomic<bool> *waitDraw = nullptr;   // a signal is being measured: calculating disturbs 868 MHz, so wait
inline bool stopped() {
    if (!stopDraw || xTaskGetCurrentTaskHandle() != stopTask) return false;
    while (waitDraw && *waitDraw && !*stopDraw) vTaskDelay(1);
    return *stopDraw;
}
inline bool filled = false; // buffer holds a picture (not fresh memory)

inline uint16_t blend(uint16_t dst, uint16_t ink, int a) {
    if (a <= 0) return dst;
    if (a >= 255) return ink;
    const int r = ((dst >> 11) * (255 - a) + (ink >> 11) * a) / 255;
    const int g = (((dst >> 5) & 63) * (255 - a) + ((ink >> 5) & 63) * a) / 255;
    const int b = ((dst & 31) * (255 - a) + (ink & 31) * a) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
inline bool toVeil = false;     // draw into the layer over a running video instead of the picture
inline void put(int x, int y, uint16_t ink, int a) {
    if (toVeil) { UltraVeil::put(x, y, ink, a); return; }
    if (x < 0 || y < 0 || x >= s.W || y >= s.H) return;
    uint16_t &d = s.px[(size_t)y * s.W + x];
    d = blend(d, ink, a);
}
inline bool begin(int W, int H) {
    if (s.px && s.W * s.H >= W * H) { s.W = W; s.H = H; return true; }
    if (s.px) heap_caps_free(s.px);
    s.px = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    filled = false;
    s.W = s.px ? W : 0; s.H = s.px ? H : 0;
    return s.px != nullptr;
}
inline void end() { if (s.px) heap_caps_free(s.px); s = Surface{}; }
inline void show() {
    GuitionCanvasGuard g;
    const bool swap = tft.getSwapBytes();
    tft.setSwapBytes(true); // native RGB565
    const int band = stopDraw ? 32 : s.H;
    for (int y = 0; y < s.H; y += band) {
        if (stopped()) { canvasHoldFlush(3000); break; } // half a picture is not shown, the next one releases it
        tft.pushImage(0, y, s.W, min(band, s.H - y), s.px + (size_t)y * s.W);
    }
    tft.setSwapBytes(swap);
}
// picture centred on black (same geometry as push())
inline void picture(const uint16_t *px, int w, int h) {
    const auto f = UltraPics::fit(w, h, s.W, s.H);
    filled = true;
    memset(s.px, 0, (size_t)s.W * s.H * 2);
    if (!px) return;
    for (int y = 0; y < f.ch; ++y)
        memcpy(s.px + (size_t)(f.dstY + y) * s.W + f.dstX, px + (size_t)(f.srcY + y) * w + f.srcX, (size_t)f.cw * 2);
}
// rounded box; r < 0 = half height (circle, pill)
inline void pill(const Box &b, uint16_t ink = 0, int alpha = kDark, float r = -1) {
    if (r < 0) r = min(b.w, b.h) / 2.f;
    for (int y = 0; y < b.h && !stopped(); ++y)
        for (int x = 0; x < b.w; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float cx = px < r ? r : (px > b.w - r ? b.w - r : px), cy = py < r ? r : (py > b.h - r ? b.h - r : py);
            const float d = r + 0.5f - sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
            if (d > 0) put(b.x + x, b.y + y, ink, (int)(alpha * min(d, 1.f)));
        }
}
inline uint16_t textInk = 0xFFFF; // colour of text and drawn symbols
struct Ink { // for one block
    uint16_t old = textInk;
    explicit Ink(uint16_t c) { textInk = c; }
    ~Ink() { textInk = old; }
};
inline void line(float ax, float ay, float bx, float by, float half) {
    if (stopped()) return;
    const int x0 = (int)floorf(min(ax, bx) - half - 1), x1 = (int)ceilf(max(ax, bx) + half + 1);
    const int y0 = (int)floorf(min(ay, by) - half - 1), y1 = (int)ceilf(max(ay, by) + half + 1);
    const float vx = bx - ax, vy = by - ay, vv = max(0.001f, vx * vx + vy * vy);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float t = constrain(((px - ax) * vx + (py - ay) * vy) / vv, 0.f, 1.f);
            const float dx = px - ax - t * vx, dy = py - ay - t * vy;
            const float c = half + 0.5f - sqrtf(dx * dx + dy * dy);
            if (c > 0) put(x, y, textInk, (int)(255 * min(c, 1.f)));
        }
}
// filled triangle pointing right (dir 1) or left (-1), 4x4 coverage
inline void tri(float cx, float cy, float w, float h, int dir) {
    for (int y = (int)(cy - h / 2) - 1; y <= (int)(cy + h / 2) + 1; ++y)
        for (int x = (int)(cx - w / 2) - 1; x <= (int)(cx + w / 2) + 1; ++x) {
            int hit = 0;
            for (int k = 0; k < 16; ++k) {
                const float fx = (x + (k % 4 + 0.5f) / 4 - cx) * dir + w / 2, fy = y + (k / 4 + 0.5f) / 4 - cy;
                hit += fx >= 0 && fx <= w && fabsf(fy) <= (w - fx) / w * h / 2;
            }
            if (hit) put(x, y, textInk, hit * 255 / 16);
        }
}
// filled polygon (even-odd), 4x4 coverage
struct Pt { float x, y; };
inline void poly(const Pt *p, int n) {
    float x0 = p[0].x, x1 = x0, y0 = p[0].y, y1 = y0;
    for (int i = 1; i < n; ++i) { x0 = min(x0, p[i].x); x1 = max(x1, p[i].x); y0 = min(y0, p[i].y); y1 = max(y1, p[i].y); }
    for (int y = (int)floorf(y0); y <= (int)ceilf(y1); ++y)
        for (int x = (int)floorf(x0); x <= (int)ceilf(x1); ++x) {
            int hit = 0;
            for (int k = 0; k < 16; ++k) {
                const float fx = x + (k % 4 + 0.5f) / 4, fy = y + (k / 4 + 0.5f) / 4;
                bool in = false;
                for (int i = 0, j = n - 1; i < n; j = i++)
                    if ((p[i].y > fy) != (p[j].y > fy) && fx < (p[j].x - p[i].x) * (fy - p[i].y) / (p[j].y - p[i].y) + p[i].x) in = !in;
                hit += in;
            }
            if (hit) put(x, y, textInk, hit * 255 / 16);
        }
}
inline void plot(int x, int y, uint16_t c) { put(x, y, textInk, ((c >> 5) & 63) * 255 / 63); } // grey = coverage
inline void text(const char *t, int x, int midY, int font = kFont) {
    if (stopped()) return;
    const auto &f = UltraType::font(font);
    UltraMenu::Plot old = UltraMenu::plot();
    UltraMenu::plot() = plot;
    UltraMenu::text(f, t, x, UltraMenu::baseFor(f, midY), 0, 0xFFFF, 0);
    UltraMenu::plot() = old;
}
inline int textW(const char *t, int font = kFont) { if (stopped()) return 0; return UltraMenu::width(UltraType::font(font), t); }
inline void label(const Box &b, const char *t, int font = kFont) { text(t, b.x + (b.w - textW(t, font)) / 2, b.y + b.h / 2, font); }

// relative sRGB luminance of the real RGB565 colour
inline float luminance(uint16_t c) {
    auto lin = [](float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * lin((c >> 11) / 31.f) + 0.7152f * lin(((c >> 5) & 63) / 63.f) + 0.0722f * lin((c & 31) / 31.f);
}
inline uint16_t inkOn(uint16_t ground) { return luminance(ground) >= 0.179f ? 0x0000 : 0xFFFF; }
// label on a coloured button: black or white, whichever has the higher contrast
inline void labelOn(const Box &b, const char *t, uint16_t ground) {
    Ink ink(inkOn(ground));
    label(b, t);
}
// small note in the middle of whatever is in the buffer (long loads)
inline void note(const char *t) {
    const Box b{(s.W - textW(t) - 44) / 2, s.H / 2 - 24, textW(t) + 44, 48};
    pill(b);
    label(b, t);
    show();
}
inline Box closeBox() { return {s.W - kSideX - kBtn, kTop, kBtn, kBtn}; }
inline bool closeHit(int x, int y) { return closeBox().hit(x, y, 6); }
inline void drawClose(int ground = -1) { // ground: opaque colour (remote), else dark glass on the picture
    const Box b = closeBox();
    if (ground < 0) pill(b);
    else pill(b, (uint16_t)ground, 255);
    const float cx = b.x + b.w / 2.f, cy = b.y + b.h / 2.f, d = 9;
    line(cx - d, cy - d, cx + d, cy + d, 1.5f);
    line(cx - d, cy + d, cx + d, cy - d, 1.5f);
}
inline void drawCount(const char *t) {
    const Box b{kSideX, kTop, max(88, textW(t) + 32), kBtn};
    pill(b);
    label(b, t);
}
} // namespace UltraOv
