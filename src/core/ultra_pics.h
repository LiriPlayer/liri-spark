#pragma once
// Liri Spark P2: JPEG pictures from SD for the start screen and the dial.
// Pure decode core (no SD, no display): also compiled by the PC tests against
// the real JPEGDecoder library. Every failure returns a short German text and
// leaves nothing allocated.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace UltraPics {
static constexpr size_t kMaxFile = 512 * 1024; // larger files are refused before reading
static constexpr int kMaxSide = 512;           // covers 410x502 portrait and 502x410 landscape
struct Image {
    uint16_t *px = nullptr; // native RGB565, row-major, w*h
    int w = 0, h = 0;
    const char *err = nullptr;
};
static inline bool looksJpeg(const uint8_t *d, size_t n) {
    return d && n >= 4 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF;
}
// picojpeg pads a cut file with zeros and reports success: require the end
// marker (FF D9) within the last bytes, so half-copied files are refused.
static inline bool hasEnd(const uint8_t *d, size_t n) {
    const size_t from = n > 256 ? n - 256 : 2;
    for (size_t i = n - 1; i > from; --i)
        if (d[i] == 0xD9 && d[i - 1] == 0xFF) return true;
    return false;
}
// Dec: JPEGDecoder-like (decodeArray, read, abort, width, height, MCUWidth,
// MCUHeight, MCUx, MCUy, MCUSPerRow, MCUSPerCol, pImage).
template <class Dec, class Alloc, class Free>
Image decode(Dec &dec, const uint8_t *data, size_t size, int maxW, int maxH, Alloc alloc, Free release) {
    Image r;
    if (!size) { r.err = "Datei leer"; return r; }
    if (size > kMaxFile) { r.err = "Datei zu gross"; return r; }
    if (!looksJpeg(data, size)) { r.err = "Kein JPG"; return r; }
    if (!hasEnd(data, size)) { r.err = "Bild unvollständig"; return r; }
    dec.abort();
    if (!dec.decodeArray(data, (uint32_t)size)) { dec.abort(); r.err = "JPG-Art nicht unterstützt"; return r; }
    const int w = dec.width, h = dec.height;
    if (w <= 0 || h <= 0 || dec.MCUWidth <= 0 || dec.MCUHeight <= 0) { dec.abort(); r.err = "Bild beschädigt"; return r; }
    if (w > maxW || h > maxH) { dec.abort(); r.err = "Bild zu gross"; return r; }
    uint16_t *px = (uint16_t *)alloc((size_t)w * h * 2);
    if (!px) { dec.abort(); r.err = "Speicher knapp"; return r; }
    memset(px, 0, (size_t)w * h * 2);
    const long want = (long)dec.MCUSPerRow * dec.MCUSPerCol;
    long got = 0;
    const int mw = dec.MCUWidth, mh = dec.MCUHeight;
    while (dec.read()) {
        const int x0 = dec.MCUx * mw, y0 = dec.MCUy * mh;
        const uint16_t *src = dec.pImage;
        if (src && x0 < w && y0 < h) {
            const int cw = (x0 + mw <= w) ? mw : w - x0;
            const int ch = (y0 + mh <= h) ? mh : h - y0;
            for (int y = 0; y < ch; ++y) memcpy(px + (size_t)(y0 + y) * w + x0, src + (size_t)y * mw, (size_t)cw * 2);
        }
        ++got;
    }
    dec.abort();
    if (got < want) { release(px); r.err = "Bild beschädigt"; return r; }
    r.px = px; r.w = w; r.h = h;
    return r;
}
// Source/destination rectangle to show an image centred on a w x h surface;
// larger images are cropped around the centre.
struct Fit { int dstX, dstY, srcX, srcY, cw, ch; };
static inline Fit fit(int iw, int ih, int w, int h) {
    Fit f{};
    if (iw <= w) { f.dstX = (w - iw) / 2; f.srcX = 0; f.cw = iw; }
    else { f.dstX = 0; f.srcX = (iw - w) / 2; f.cw = w; }
    if (ih <= h) { f.dstY = (h - ih) / 2; f.srcY = 0; f.ch = ih; }
    else { f.dstY = 0; f.srcY = (ih - h) / 2; f.ch = h; }
    return f;
}
// Only plain file names inside our folder: no path, no "..", .jpg/.jpeg.
static inline bool safeName(const char *s) {
    if (!s) return false;
    const size_t n = strlen(s);
    if (n < 5 || n > 40 || s[0] == '.') return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (c == '/' || c == '\\' || c == ':' || (unsigned char)c < 32) return false;
    }
    auto ends = [&](const char *e) {
        const size_t k = strlen(e);
        if (n < k) return false;
        for (size_t i = 0; i < k; ++i) {
            char c = s[n - k + i];
            if (c >= 'A' && c <= 'Z') c += 32;
            if (c != e[i]) return false;
        }
        return true;
    };
    return ends(".jpg") || ends(".jpeg");
}
} // namespace UltraPics
