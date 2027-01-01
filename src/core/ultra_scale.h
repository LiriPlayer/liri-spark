// Turn and scale a picture that arrives in pieces (26.12.2026, landscape and automatic turning).
// The CO5300 cannot turn a picture (MADCTL only mirrors), the canvas turns in software and the direct
// video output has to do the same: every piece of a frame is written turned into its stripe.
// Scaling is bilinear, piece by piece as JPEGDEC delivers them (2048 pixels, one MCU row high): only the
// last 3 rows of the previous MCU row and the last 3 columns of the previous piece are kept. The result
// is bit for bit the same as scaling the whole frame at once (whole(), used for the still picture).
// Free of Arduino types: PC test medien/f7/test_scale.cpp.
// Ausfall: no memory for a Band -> the caller decodes on one core or uses the canvas.
#pragma once
#include <stdint.h>
#include <string.h>

#if defined(__XTENSA__)
#pragma GCC push_options
#pragma GCC optimize("O3", "no-tree-loop-distribute-patterns")
#endif
namespace UltraScale {
constexpr int kKeep = 3;        // rows / columns kept: enough down to half size
constexpr int kMaxMcu = 16;

// how the picture lies on the panel: k quarter turns, same as Arduino_Canvas (0 = portrait of the watch)
struct Turn {
    int k = 0, PW = 0, PH = 0;  // panel size
    struct Win { int x, y, w, h, base, di, dj; }; // pixel (i, j) of the piece -> px[base + i * di + j * dj]
    Win win(int x, int y, int w, int h) const {
        switch (k & 3) {
        case 1: return {PW - y - h, x, h, w, h - 1, h, -1};
        case 2: return {PW - x - w, PH - y - h, w, h, w * h - 1, -1, -w};
        case 3: return {y, PH - x - w, h, w, (w - 1) * h, -h, 1};
        default: return {x, y, w, h, 0, 1, w};
        }
    }
    void at(int x, int y, int &px, int &py) const {
        switch (k & 3) {
        case 1: px = PW - 1 - y; py = x; break;
        case 2: px = PW - 1 - x; py = PH - 1 - y; break;
        case 3: px = y; py = PH - 1 - x; break;
        default: px = x; py = y;
        }
    }
};

// one axis: `in` source pixels -> `out` pixels, pixel centres aligned
struct Axis {
    int in = 0, out = 0;
    uint32_t step = 65536;
    void set(int i, int o) { in = i; out = o; step = ((uint32_t)i << 16) / (uint32_t)o; }
    bool plain() const { return in == out; }
    int32_t pos(int x) const { // 16.16, never left of the first pixel
        const int32_t p = (int32_t)((uint32_t)x * step + step / 2) - 32768;
        return p < 0 ? 0 : p;
    }
    // number of output pixels (even) that need nothing behind source pixel `have` - 1
    int ready(int have) const {
        if (have >= in) return out;
        if (plain()) return have & ~1;
        int n = (int)(((uint64_t)have << 16) / step) + 2;
        if (n > out) n = out;
        while (n > 0 && (pos(n - 1) >> 16) + 1 >= have) --n;
        return n & ~1;
    }
};

// whole picture into W x H; within 2 % of the real size it stays as it is
struct Fit { int x = 0, y = 0, w = 0, h = 0; };
inline Fit fit(int iw, int ih, int W, int H, int maxUp = 2) {
    Fit f;
    int w = W, h = (ih * W + iw / 2) / iw;
    if (h > H) { h = H; w = (iw * H + ih / 2) / ih; }
    if (w > iw * maxUp || h > ih * maxUp) { w = iw * maxUp; h = ih * maxUp; }
    if (iw <= W && ih <= H && w * 50 <= iw * 51) { w = iw; h = ih; } // not worth the blur
    else {
        w -= ((W - w) % 4 + 4) % 4 ? 4 - ((W - w) % 4) : 0; // black border even on both sides
        h -= ((H - h) % 4 + 4) % 4 ? 4 - ((H - h) % 4) : 0;
        if (w < 2) w = 2;
        if (h < 2) h = 2;
    }
    f.w = w & ~1; f.h = h & ~1;
    f.x = ((W - w) / 2) & ~1; f.y = ((H - h) / 2) & ~1;
    return f;
}

// RGB565 spread over 32 bits: all three channels blended with one multiplication each side
inline uint32_t spread(uint32_t c) { return (c | c << 16) & 0x07E0F81Fu; }
// a * (32 - f) + b * f with one multiplication (exact modulo 2^32)
inline uint32_t mix(uint32_t a, uint32_t b, uint32_t f) { return (((a << 5) + (b - a) * f + 0x02008010u) >> 5) & 0x07E0F81Fu; }
inline uint16_t pack(uint32_t c) { return (uint16_t)(c | c >> 16); }
inline uint16_t swap16(uint16_t c) { return (uint16_t)(c << 8 | c >> 8); }

// largest stripe (pixels) a piece can turn into
inline int maxPiece(const Axis &ax, const Axis &ay, int pw, int ph) {
    int a = 0, b = 0;
    for (int x = 0; x < ax.in; x += pw) { const int n = ax.ready(x + pw) - ax.ready(x); if (n > a) a = n; }
    for (int y = 0; y < ay.in; y += ph) { const int n = ay.ready(y + ph) - ay.ready(y); if (n > b) b = n; }
    return a * b;
}
inline int maxWidth(const Axis &ax, int pw) {
    int a = 0;
    for (int x = 0; x < ax.in; x += pw) { const int n = ax.ready(x + pw) - ax.ready(x); if (n > a) a = n; }
    return a;
}

// what one decoder remembers between its pieces
struct Band {
    Axis ax, ay;
    int lineCap = 0;
    uint16_t *tail = nullptr;                    // kKeep rows of the previous MCU row, full width
    uint32_t *line[2] = {nullptr, nullptr};      // two source rows, already scaled sideways
    uint16_t col[kMaxMcu + kKeep][kKeep];        // last columns of the previous piece, rows -kKeep..
    static size_t bytes(int maxIn, int cap) { return (size_t)maxIn * kKeep * 2 + (size_t)cap * 8 + 16; }
    void attach(void *mem, int maxIn, int cap) {
        lineCap = cap;
        line[0] = (uint32_t *)mem; line[1] = line[0] + cap;
        tail = (uint16_t *)(line[1] + cap);
        (void)maxIn;
    }
    void set(const Axis &x, const Axis &y) { ax = x; ay = y; memset(tail, 0, (size_t)x.in * kKeep * 2); }
    // output rows / columns that belong to this piece
    void range(int px, int pw, int y, int ph, int &x0, int &x1, int &y0, int &y1) const {
        x0 = px ? ax.ready(px) : 0; x1 = ax.ready(px + pw);
        y0 = y ? ay.ready(y) : 0; y1 = ay.ready(y + ph);
    }
    // source row r (relative to the piece, from -kKeep) scaled sideways for output columns [x0, x1)
    void sideways(uint32_t *to, int r, const uint16_t *src, int stride, int px, int pw, int x0, int x1) const {
        const uint16_t *row = r < 0 ? tail + (size_t)(r + kKeep) * ax.in + px : src + (size_t)r * stride;
        const uint16_t *left = col[r + kKeep] + kKeep; // left[-1] is the pixel in front of the piece
        uint32_t p = (uint32_t)ax.pos(x0);
        int x = x0;
        for (; x < x1; ++x) { // reaches into the previous piece
            p = (uint32_t)ax.pos(x);
            const int i = (int)(p >> 16) - px;
            if (i >= 0) break;
            *to++ = mix(spread(left[i]), spread(i + 1 < 0 ? left[i + 1] : row[i + 1]), p >> 11 & 31);
        }
        const int lastPair = pw - 2;
        const uint32_t step = ax.step;
        // the first pixels may be clamped to position 0: let pos() decide until it grows evenly
        for (; x < x1 && x < 2; ++x) {
            p = (uint32_t)ax.pos(x);
            const int i = (int)(p >> 16) - px;
            *to++ = i > lastPair ? spread(row[pw - 1]) : mix(spread(row[i]), spread(row[i + 1]), p >> 11 & 31);
        }
        if (x >= x1) return;
        p = (uint32_t)ax.pos(x) - ((uint32_t)px << 16);
        int n = lastPair < 0 ? 0 : (int)((((uint32_t)(lastPair + 1) << 16) - p + step - 1) / step); // pixels with both neighbours here
        if (((uint32_t)(lastPair + 1) << 16) <= p) n = 0;
        if (n > x1 - x) n = x1 - x;
        x += n;
        for (uint32_t *e = to + n; to != e; p += step) {
            const uint16_t *q = row + (p >> 16);
            const uint32_t a = spread(q[0]), b = spread(q[1]);
            *to++ = mix(a, b, p >> 11 & 31);
        }
        for (; x < x1; ++x) *to++ = spread(row[pw - 1]); // right edge of the picture
    }
    static void row(const uint32_t *a, const uint32_t *b, int n, uint32_t f, uint16_t *d, int di) {
        for (const uint32_t *e = a + n; a != e; d += di) {
            const uint32_t u = *a++, v = *b++;
            const uint32_t c = mix(u, v, f);
            // red and blue below bit 16, green above; straight into panel byte order
            const uint32_t l = c | c >> 16;
            *d = (uint16_t)(l << 8 | (l >> 8 & 255));
        }
    }
    // output block [x0, x1) x [y0, y1) of the piece at (px, y), turned into `out`; big = panel byte order
    void draw(const uint16_t *src, int stride, int px, int pw, int y, int ph, int x0, int x1, int y0, int y1,
              uint16_t *out, const Turn::Win &w, bool big) {
        int have[2] = {-1000, -1000};
        const int n = x1 - x0;
        for (int j = y0; j < y1; ++j) {
            const uint32_t p = (uint32_t)ay.pos(j);
            const int i = (int)(p >> 16);
            const int r0 = i - y, r1 = (i + 1 < ay.in ? i + 1 : ay.in - 1) - y;
            const uint32_t f = p >> 11 & 31;
            if (have[0] != r0) {
                if (have[1] == r0) { uint32_t *t = line[0]; line[0] = line[1]; line[1] = t; have[1] = have[0]; }
                else sideways(line[0], r0, src, stride, px, pw, x0, x1);
                have[0] = r0;
            }
            if (have[1] != r1) { sideways(line[1], r1, src, stride, px, pw, x0, x1); have[1] = r1; }
            const uint32_t *a = line[0], *b = line[1];
            uint16_t *d = out + w.base + (j - y0) * w.dj;
            const int di = w.di;
            (void)ph;
            if (big) row(a, b, n, f, d, di);
            else for (int k = 0; k < n; ++k, d += di) *d = pack(mix(a[k], b[k], f));
        }
    }
    // after draw(): remember the edges for the next piece and the next MCU row
    void keep(const uint16_t *src, int stride, int px, int pw, int ph) {
        if (pw >= kKeep) {
            for (int r = 0; r < kKeep; ++r) memcpy(col[r], tail + (size_t)r * ax.in + px + pw - kKeep, kKeep * 2);
            for (int r = 0; r < ph; ++r) memcpy(col[r + kKeep], src + (size_t)r * stride + pw - kKeep, kKeep * 2);
        }
        if (ph >= kKeep)
            for (int r = 0; r < kKeep; ++r) memcpy(tail + (size_t)r * ax.in + px, src + (size_t)(ph - kKeep + r) * stride, (size_t)pw * 2);
    }
};
// 1:1 piece, only turned; pixels are copied as they are
inline void copy(const uint16_t *src, int stride, int w, int h, uint16_t *out, const Turn::Win &t) {
    if (t.di == 1) { for (int j = 0; j < h; ++j) memcpy(out + t.base + j * t.dj, src + (size_t)j * stride, (size_t)w * 2); return; }
    for (int j = 0; j < h; ++j) {
        const uint16_t *s = src + (size_t)j * stride;
        uint16_t *d = out + t.base + j * t.dj;
        for (int i = 0; i < w; ++i, d += t.di) *d = s[i];
    }
}
// whole picture at once, native byte order; b: Band with lineCap >= x.out
inline void whole(Band &b, const uint16_t *src, const Axis &x, const Axis &y, uint16_t *out) {
    b.set(x, y);
    const Turn::Win w{0, 0, x.out, y.out, 0, 1, x.out};
    b.draw(src, x.in, 0, x.in, 0, y.in, 0, x.out, 0, y.out, out, w, false);
}
} // namespace UltraScale
#if defined(__XTENSA__)
#pragma GCC pop_options
#endif
