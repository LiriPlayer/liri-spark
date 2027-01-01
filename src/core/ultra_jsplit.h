// Split one baseline JPEG into two independent parts at a restart marker (25.12.2026, video V1b).
// Files with one restart interval per MCU row (ffmpeg: -slices N, our converter) stay plain MJPEG,
// every other player reads them; here each core decodes its own rows with its own JPEGDEC.
// Free of Arduino types: PC test medien/f1/test_split.cpp compares both parts with a full decode.
// Ausfall: no/other restart interval, odd header, marker missing -> parse/cut return false and the
// caller decodes the frame in one piece.
#pragma once
#include <stdint.h>
#include <string.h>

namespace UltraJSplit {
struct Head {
    uint32_t len = 0;      // header bytes up to the first entropy coded byte
    uint32_t hAt = 0;      // offset of the height field in SOF0
    int w = 0, h = 0, mcuH = 0, rows = 0;
    bool perRow = false;   // one restart interval = one MCU row
};
inline bool parse(const uint8_t *d, uint32_t n, Head &o) {
    o = Head{};
    if (n < 256 || d[0] != 0xFF || d[1] != 0xD8) return false;
    uint32_t p = 2;
    int dri = 0, mcuW = 0;
    while (p + 4 <= n) {
        if (d[p] != 0xFF) return false;
        const uint8_t m = d[p + 1];
        if (m == 0xFF) { p++; continue; }
        const uint32_t l = d[p + 2] << 8 | d[p + 3];
        if (l < 2 || p + 2 + l > n) return false;
        const uint8_t *b = d + p + 4;
        if (m == 0xC0) {
            if (l < 11 || b[0] != 8) return false;
            o.hAt = p + 5;
            o.h = b[1] << 8 | b[2]; o.w = b[3] << 8 | b[4];
            const bool colour = b[5] == 3;
            mcuW = colour ? (b[7] >> 4) * 8 : 8;
            o.mcuH = colour ? (b[7] & 15) * 8 : 8;
        } else if (m > 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) return false; // progressive & co
        else if (m == 0xDD) dri = b[0] << 8 | b[1];
        else if (m == 0xDA) { o.len = p + 2 + l; break; }
        p += 2 + l;
    }
    if (!o.len || !o.w || !o.h || !mcuW || !o.mcuH) return false;
    o.rows = (o.h + o.mcuH - 1) / o.mcuH;
    o.perRow = dri == (o.w + mcuW - 1) / mcuW;
    return true;
}
// offset of the marker in front of MCU row `row` (1 <= row < rows), 0 = not there
inline uint32_t cut(const uint8_t *d, uint32_t n, const Head &h, int row) {
    const uint8_t *p = d + h.len, *e = d + n - 1;
    int k = 0;
    while (p < e) {
        p = (const uint8_t *)memchr(p, 0xFF, e - p);
        if (!p) return 0;
        if (p[1] >= 0xD0 && p[1] <= 0xD7) {
            if (p[1] != 0xD0 + (k & 7)) return 0; // a marker is missing: do not guess
            if (++k == row) return p - d;
        } else if (p[1] == 0xD9) return 0;
        p += 2;
    }
    return 0;
}
// virtual file: own copy of the header with the height of this part + a piece of the frame
constexpr uint32_t kMaxHead = 1024;
struct Part {
    uint8_t head[kMaxHead];
    uint32_t headLen = 0;
    const uint8_t *data = nullptr;
    uint32_t dataLen = 0;
    int y0 = 0, h = 0;     // picture rows of this part
    void set(const uint8_t *d, const Head &hd, uint32_t from, uint32_t to, int y, int height) {
        memcpy(head, d, hd.len);
        headLen = hd.len;
        head[hd.hAt] = (uint8_t)(height >> 8); head[hd.hAt + 1] = (uint8_t)height;
        data = d + from; dataLen = to - from;
        y0 = y; h = height;
    }
    int32_t size() const { return (int32_t)(headLen + dataLen); }
    int32_t read(int32_t pos, uint8_t *out, int32_t n) const {
        if (n > size() - pos) n = size() - pos;
        if (n <= 0) return 0;
        int32_t done = 0;
        if (pos < (int32_t)headLen) {
            done = (int32_t)headLen - pos < n ? (int32_t)headLen - pos : n;
            memcpy(out, head + pos, done);
        }
        if (done < n) memcpy(out + done, data + (pos + done - headLen), n - done);
        return n;
    }
};
// rows [0, row) -> a, rows [row - before, rows) -> b; false = decode in one piece
inline bool split(const uint8_t *d, uint32_t n, const Head &h, int row, Part &a, Part &b, int before = 0) {
    if (!h.perRow || h.len > kMaxHead || row < 1 || row >= h.rows) return false;
    const uint32_t c = cut(d, n, h, row);
    if (!c) return false;
    a.set(d, h, h.len, c, 0, row * h.mcuH);
    if (before > row) before = row;
    const int from = row - before;
    const uint32_t c2 = !before ? c + 2 : from ? cut(d, n, h, from) + 2 : h.len;
    b.set(d, h, c2, n, from * h.mcuH, h.h - from * h.mcuH);
    // JPEGDEC refuses files below 256 bytes (tables alone are longer, so this never cuts real frames)
    return a.size() >= 256 && b.size() >= 256;
}
} // namespace UltraJSplit
