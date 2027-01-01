#pragma once
#include <stdint.h>
// Physical 410x502 CO5300, also used rotated. Leave room for the curved glass.
// Distances from the short edge: 10 px at the status line, 40 at the title,
// 66 at the list, 12 under the footer. Keep the whole middle of the panel.
namespace UltraUI {
constexpr int statusInset = 90;
constexpr int titleInset = 50;
constexpr int listInset = 28;
constexpr int listTop = 66;
constexpr int bottomGap = 20; // above the 36 px footer
constexpr int footerInset = 86;
constexpr int footerHeight = 24;
constexpr int closeWidth = 46;
constexpr int previewMs = 500;

inline int footerEdge(int width, int index) {
    return footerInset + (width - 2 * footerInset) * index / 3;
}

// eigen 13d: bottom navigation of the tile menus (< home >). Drawn as one
// capsule as wide as the tile grid. The hit zones are larger than the drawing:
// the full panel width without gaps, from just under the tiles (which end at
// height-50) down to the bottom edge, because the finger lands lower than aimed.
constexpr int navPad = 34;
constexpr int navHeight = 54;
constexpr int navHitAbove = 48; // hit zone starts at height-48
inline int navTop(int height) { return height - 44; }
inline int navEdge(int width, int index) { return navPad + (width - 2 * navPad) * index / 3; }
// -1 outside, 0 previous page, 1 home/back, 2 next page.
inline int navSlot(int width, int height, int x, int y) {
    if (y < height - navHitAbove) return -1;
    return x < navEdge(width, 1) ? 0 : (x < navEdge(width, 2) ? 1 : 2);
}

// E2 (Menü+Design-Plan §6): tile menus show one action at the bottom (home/back pill in the
// middle) and page dots at the top right. No hidden zones: the bottom corners do nothing, pages
// change by swipe, by the hardware keys or by a tap on the dots (next page, wraps).
constexpr int pillWidth = 154;
constexpr int pillHit = 100;     // half width of the pill's hit zone (wider than the drawing)
// S15 (Codex-Abnahme S14): one geometry for drawing, header limits and hit zone, inside the R128 glass.
// Landscape: rings of 10 px, last centre 56 px from the right edge (446,42), pitch 18, growing to the left.
// Portrait: active bar 27 x 9, dots 9 x 9, gap 5, right edge at x 366, y 44.
constexpr int dotsRight = 56, dotsPitch = 18, dotsMax = 5;
constexpr int pagerRight = 44, pagerBar = 27, pagerDot = 9, pagerGap = 5;
constexpr int pagerHitTop = 4, pagerHitBottom = 63;   // inclusive, never over a tile
inline int dotsShown(int pages) { return pages < dotsMax ? pages : dotsMax; }
inline int pagerY(bool landscape) { return landscape ? 42 : 44; }
// Landscape: centre of the first dot. Portrait: left edge of the row.
inline int pagerX(int width, bool landscape, int pages) {
    const int more = dotsShown(pages) - 1;
    return landscape ? width - dotsRight - more * dotsPitch
                     : width - pagerRight - pagerBar - more * (pagerDot + pagerGap);
}
// Left edge of the field that is cleared behind the row.
inline int pagerClearX(int width, bool landscape, int pages) { return pagerX(width, landscape, pages) - (landscape ? 8 : 6); }
// -1 nothing, 1 home/back, 2 next page (dots, only with pages > 1).
// E5e (Codex-Abnahme 22.12. Entscheid 6): die Fussaktion beginnt erst unter der letzten Kachelzeile.
// Quer: x 151..350, y 341..405 (einschliesslich; Kacheln enden bei y 336/337).
// Hoch: ab y 420 (alle Raster enden bei y 419), x wie bisher.
constexpr int pillTopLandscape = 341, pillTopPortrait = 420;
inline int pillTop(int width, int height) {
    const int top = width > height ? pillTopLandscape : pillTopPortrait;
    return top > height - navHitAbove ? top : height - navHitAbove;
}
inline int pillSlot(int width, int height, int x, int y, int pages) {
    if (width > height) {
        if (y >= pillTop(width, height) && y <= 405 && x >= width / 2 - 100 && x <= width / 2 + 99) return 1;
    } else if (y >= pillTop(width, height) && x >= width / 2 - pillHit && x < width / 2 + pillHit) return 1;
    const bool q = width > height;
    if (pages > 1 && y >= pagerHitTop && y <= pagerHitBottom && x >= (q ? pagerX(width, q, pages) - 12 : 275) && x < width)
        return 2;
    return -1;
}

// E2b (Menü+Design-Plan §7.5): ONE tile table for drawing and hit tests.
// Portrait: 2 x 3 from listTop, margin 34, gap 10 (unchanged since 13d).
// Landscape: 3 x 2, margin 22, top 73, bottom 74, gap 9 → 458 x 263; the pixel rest goes to the
// first columns (147/147/146 x 127). wide = file lists in landscape: 3 full-width rows.
struct Tile { int x, y, w, h; };
inline int tilesPerPage(int width, int height, bool wide) { return wide && width > height ? 3 : 6; }
inline Tile tile(int width, int height, int slot, bool wide = false) {
    if (width > height) {
        // E5: Raster wie Vorlage (73..336 bei 410 Hoehe); Fussbereich 36 px zaehlt nicht zu height.
        constexpr int pad = 22, top = 73, gap = 9;
        const int bottom = height < 400 ? 38 : 74;
        const int cols = wide ? 1 : 3, rows = wide ? 3 : 2;
        const int gw = width - 2 * pad - (cols - 1) * gap, gh = height - top - bottom - (rows - 1) * gap;
        const int col = slot % cols, row = (slot / cols) % rows;
        const int bw = gw / cols, rw = gw % cols, bh = gh / rows, rh = gh % rows;
        int x = pad, y = top;
        for (int c = 0; c < col; ++c) x += bw + (c < rw ? 1 : 0) + gap;
        for (int r = 0; r < row; ++r) y += bh + (r < rh ? 1 : 0) + gap;
        return {x, y, bw + (col < rw ? 1 : 0), bh + (row < rh ? 1 : 0)};
    }
    // E5 (Schriftprobe home/sys): Rand 24, oben 79, Abstand 9, Raster 362 x 340 (Kachel 176/177 x 107/108).
    constexpr int pad = 24, top = 79, gap = 9;
    const int gw = width - 2 * pad - gap, gh = (height - top - 47 < 340 ? height - top - 47 : 340) - 2 * gap;
    slot %= 6;
    const int col = slot % 2, row = slot / 2;
    const int bw = gw / 2, rw = gw % 2, bh = gh / 3, rh = gh % 3;
    int x = pad, y = top;
    for (int c = 0; c < col; ++c) x += bw + (c < rw ? 1 : 0) + gap;
    for (int r = 0; r < row; ++r) y += bh + (r < rh ? 1 : 0) + gap;
    return {x, y, bw + (col < rw ? 1 : 0), bh + (row < rh ? 1 : 0)};
}

struct KeyPreview {
    char glyph = 0;
    int key = -1;
    uint32_t since = 0;
    constexpr void clear() {
        glyph = 0;
        key = -1;
    }
    constexpr void show(char c, int index, uint32_t now) {
        glyph = c == ' ' ? '_' : c;
        key = index;
        since = now;
    }
    constexpr bool expire(uint32_t now) {
        if (key < 0 || uint32_t(now - since) < previewMs) return false;
        clear();
        return true;
    }
};
} // namespace UltraUI
