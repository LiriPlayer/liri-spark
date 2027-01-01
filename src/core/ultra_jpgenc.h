#pragma once
// 24.12.2026 (N4): kleiner Baseline-JPEG-Schreiber (4:4:4, Standard-Huffmantabellen) fuer den
// Zifferblatt-Ausschnitt. Statt fmt2jpg der Kamera-Bibliothek: die belegt dauerhaft 8 KB internes
// RAM (gemessen 103 -> 95 KB frei), das WLAN braucht. Hier liegt alles nur waehrend des Speicherns
// auf dem Heap. Reines C++, auch vom PC-Test uebersetzt.
// Quelle der Tabellen: ITU-T T.81 Anhang K.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace UltraJpg {
typedef bool (*Out)(void *arg, const uint8_t *d, size_t n);
static const uint8_t zigzag[64] = {0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
static const uint8_t qLum[64] = {16,11,10,16,24,40,51,61,12,12,14,19,26,58,60,55,14,13,16,24,40,57,69,56,14,17,22,29,51,87,80,62,
    18,22,37,56,68,109,103,77,24,35,55,64,81,104,113,92,49,64,78,87,103,121,120,101,72,92,95,98,112,100,103,99};
static const uint8_t qChr[64] = {17,18,24,47,99,99,99,99,18,21,26,66,99,99,99,99,24,26,56,99,99,99,99,99,47,66,99,99,99,99,99,99,
    99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99};
static const uint8_t dcLumN[16] = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0}, dcChrN[16] = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t dcVal[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t acLumN[16] = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d}, acChrN[16] = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
static const uint8_t acLumV[162] = {
0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
0xf9,0xfa};
static const uint8_t acChrV[162] = {
0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
0xf9,0xfa};

struct Enc {
    struct Code { uint16_t c; uint8_t n; };
    Out out; void *arg; bool ok;
    uint8_t buf[1024]; int len;
    uint32_t bits; int nbits;
    uint8_t q[2][64];
    Code dc[2][12], ac[2][256];
    float cosT[8][8];
    int last[3];

    void byte(uint8_t b) { buf[len++] = b; if (len == (int)sizeof buf) flush(); }
    void flush() { if (len && ok) ok = out(arg, buf, (size_t)len); len = 0; }
    void word(int v) { byte((uint8_t)(v >> 8)); byte((uint8_t)v); }
    void put(uint32_t v, int n) {
        bits = (bits << n) | (v & ((1u << n) - 1)); nbits += n;
        while (nbits >= 8) { const uint8_t b = (uint8_t)(bits >> (nbits - 8)); byte(b); if (b == 0xFF) byte(0); nbits -= 8; }
    }
    static void table(Code *t, const uint8_t *n, const uint8_t *v) {
        uint16_t code = 0; int k = 0;
        for (int len = 1; len <= 16; ++len, code <<= 1)
            for (int i = 0; i < n[len - 1]; ++i) { t[v[k]].c = code++; t[v[k++]].n = (uint8_t)len; }
    }
    static int magnitude(int v) { int a = v < 0 ? -v : v, n = 0; while (a) { ++n; a >>= 1; } return n; }
    void value(int v, int n) { if (n) put((uint32_t)(v < 0 ? v + (1 << n) - 1 : v), n); }
    void block(const float *px, int comp) {
        const int t = comp ? 1 : 0;
        float tmp[64], f[64];
        for (int y = 0; y < 8; ++y)
            for (int u = 0; u < 8; ++u) { float s = 0; for (int x = 0; x < 8; ++x) s += px[y * 8 + x] * cosT[u][x]; tmp[y * 8 + u] = s; }
        for (int v = 0; v < 8; ++v)
            for (int u = 0; u < 8; ++u) { float s = 0; for (int y = 0; y < 8; ++y) s += tmp[y * 8 + u] * cosT[v][y]; f[v * 8 + u] = s; }
        int c[64];
        for (int i = 0; i < 64; ++i) c[i] = (int)lroundf(f[zigzag[i]] / q[t][i]);
        const int d = c[0] - last[comp]; last[comp] = c[0];
        int n = magnitude(d);
        put(dc[t][n].c, dc[t][n].n); value(d, n);
        int run = 0;
        for (int i = 1; i < 64; ++i) {
            if (!c[i]) { ++run; continue; }
            while (run > 15) { put(ac[t][0xF0].c, ac[t][0xF0].n); run -= 16; }
            n = magnitude(c[i]);
            put(ac[t][run << 4 | n].c, ac[t][run << 4 | n].n); value(c[i], n);
            run = 0;
        }
        if (run) put(ac[t][0].c, ac[t][0].n);
    }
    void huff(int id, const uint8_t *n, const uint8_t *v, int count) {
        byte((uint8_t)id); for (int i = 0; i < 16; ++i) byte(n[i]); for (int i = 0; i < count; ++i) byte(v[i]);
    }
    bool run(const uint16_t *px, int w, int h, int quality) {
        const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
        for (int t = 0; t < 2; ++t)
            for (int i = 0; i < 64; ++i) {
                const int v = ((t ? qChr : qLum)[zigzag[i]] * scale + 50) / 100;
                q[t][i] = (uint8_t)(v < 1 ? 1 : (v > 255 ? 255 : v));
            }
        for (int u = 0; u < 8; ++u) for (int x = 0; x < 8; ++x)
            cosT[u][x] = 0.5f * (u ? 1.f : 0.70710678f) * cosf((2 * x + 1) * u * 3.14159265f / 16);
        table(dc[0], dcLumN, dcVal); table(dc[1], dcChrN, dcVal); table(ac[0], acLumN, acLumV); table(ac[1], acChrN, acChrV);
        word(0xFFD8);
        static const uint8_t app0[18] = {0xFF,0xE0,0,16,'J','F','I','F',0,1,1,0,0,1,0,1,0,0};
        for (uint8_t b : app0) byte(b);
        word(0xFFDB); word(2 + 2 * 65);
        for (int t = 0; t < 2; ++t) { byte((uint8_t)t); for (int i = 0; i < 64; ++i) byte(q[t][i]); }
        word(0xFFC0); word(17); byte(8); word(h); word(w); byte(3);
        for (int c = 1; c <= 3; ++c) { byte((uint8_t)c); byte(0x11); byte(c == 1 ? 0 : 1); }
        word(0xFFC4); word(2 + 4 * 17 + 2 * 12 + 2 * 162);
        huff(0x00, dcLumN, dcVal, 12); huff(0x10, acLumN, acLumV, 162); huff(0x01, dcChrN, dcVal, 12); huff(0x11, acChrN, acChrV, 162);
        word(0xFFDA); word(12); byte(3); byte(1); byte(0); byte(2); byte(0x11); byte(3); byte(0x11); byte(0); byte(63); byte(0);
        float b[3][64];
        for (int by = 0; by < h && ok; by += 8)
            for (int bx = 0; bx < w && ok; bx += 8) {
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x) {
                        const int sx = bx + x < w ? bx + x : w - 1, sy = by + y < h ? by + y : h - 1;
                        const uint16_t p = px[(size_t)sy * w + sx];
                        const float R = (float)((p >> 11) * 255 / 31), G = (float)(((p >> 5) & 63) * 255 / 63), B = (float)((p & 31) * 255 / 31);
                        b[0][y * 8 + x] = 0.299f * R + 0.587f * G + 0.114f * B - 128;
                        b[1][y * 8 + x] = -0.168736f * R - 0.331264f * G + 0.5f * B;
                        b[2][y * 8 + x] = 0.5f * R - 0.418688f * G - 0.081312f * B;
                    }
                for (int c = 0; c < 3; ++c) block(b[c], c);
            }
        if (nbits) put(0x7F, 8 - nbits); // fill the last byte with ones
        word(0xFFD9);
        flush();
        return ok;
    }
};
// px = native RGB565, w x h. false = no memory or the output failed.
inline bool encode(const uint16_t *px, int w, int h, int quality, Out out, void *arg) {
    Enc *e = (Enc *)calloc(1, sizeof(Enc));
    if (!e) return false;
    e->out = out; e->arg = arg; e->ok = true;
    const bool ok = e->run(px, w, h, quality);
    free(e);
    return ok;
}
} // namespace UltraJpg
