// 24.12.2026 (N4): eigene Fotos in jeder Grösse öffnen und den Ausschnitt fürs Zifferblatt/Startbild
// selbst wählen. user: «die Grösse stimmt nicht … drehen um 90 Grad … mit dem Finger die Position …
// die Grösse ändern mit 2 Fingern auseinanderspreizen».
// Vorher: nur JPG bis 512 x 512 und 512 kB (sonst «Bild zu gross»), kein Ausschnitt.
// Jetzt: JPEGDEC liest direkt von SD und verkleinert beim Dekodieren (1/2, 1/4, 1/8); Handyfoto-
// Drehung (EXIF) wird beachtet. Gespeichert wird immer eine NEUE Datei «<name>-uhr.jpg» in
// Bildschirmgrösse, das Original bleibt unverändert.
// Ausfall: Datei kaputt/zu wenig Speicher -> Meldung, alte Wahl bleibt; Schreiben scheitert -> halbe
// Datei wird gelöscht; zweiter Finger nicht erkannt -> Knopf «Grösse» schaltet die Grösse um.
// Included by ultra_pics.cpp after ultra_overlay.inc.
#include <JPEGDEC.h>
// PNGdec leaks macros: "local" breaks the NimBLE headers, MOTOSHORT/MOTOLONG replace those of JPEGDEC.
#pragma push_macro("MOTOSHORT")
#pragma push_macro("MOTOLONG")
#undef MOTOSHORT
#undef MOTOLONG
#include <PNGdec.h>
#pragma pop_macro("MOTOSHORT")
#pragma pop_macro("MOTOLONG")
#undef local
#include <new>
#include "ultra_jpgenc.h"
#include "ultra_zoom.h"

namespace UltraPhoto {
struct Photo { uint16_t *px = nullptr; int w = 0, h = 0, rot = 0; bool prog = false; const char *err = nullptr; };
void release(Photo &p) { if (p.px) psFree(p.px); p = Photo{}; }

struct Target { uint16_t *px; int w, h; };
Target target{};
int origW = 0, origH = 0; // size of the last opened file (Infos)
int draw(JPEGDRAW *p) {
    const int n = min(p->iWidth, target.w - p->x);
    if (n <= 0) return 1;
    for (int y = 0; y < p->iHeight && p->y + y < target.h; ++y)
        memcpy(target.px + (size_t)(p->y + y) * target.w + p->x, p->pPixels + (size_t)y * p->iWidth, (size_t)n * 2);
    return 1;
}
int32_t readCb(JPEGFILE *f, uint8_t *b, int32_t n) {
    File *file = (File *)f->fHandle;
    if (n > f->iSize - f->iPos) n = f->iSize - f->iPos;
    if (n <= 0) return 0;
    const int32_t got = file->read(b, n);
    if (got > 0) f->iPos += got;
    return got < 0 ? 0 : got;
}
int32_t seekCb(JPEGFILE *f, int32_t pos) {
    if (pos < 0) pos = 0;
    if (pos >= f->iSize) pos = f->iSize - 1;
    f->iPos = pos;
    ((File *)f->fHandle)->seek(pos);
    return pos;
}
void closeCb(void *) {}

// N10 · PNG (phone screenshots): line by line from the card, shrunk by a whole factor while reading (average of
// f x f pixels), transparent parts on black. Bruce's drawPNG stops at the screen width.
// Failure: interlaced, wider than 2047 px or broken -> error text in place, swiping goes on.
struct PngSink { PNG *png; Photo *to; int f, rows; uint16_t *line, *sum; };
int32_t pngRead(PNGFILE *f, uint8_t *b, int32_t n) {
    const int32_t got = ((File *)f->fHandle)->read(b, n);
    if (got > 0) f->iPos += got;
    return got < 0 ? 0 : got;
}
int32_t pngSeek(PNGFILE *f, int32_t pos) { ((File *)f->fHandle)->seek(pos); f->iPos = pos; return pos; }
void pngClose(void *) {}
File *pngFile = nullptr;
void *pngHandle(const char *, int32_t *size) { *size = (int32_t)pngFile->size(); return pngFile; }
int pngLine(PNGDRAW *d) {
    PngSink &s = *(PngSink *)d->pUser;
    Photo &p = *s.to;
    s.png->getLineAsRGB565(d, s.line, PNG_RGB565_LITTLE_ENDIAN, 0);
    const int y = d->y / s.f;
    if (y >= p.h) return 1;
    if (s.f == 1) { memcpy(p.px + (size_t)y * p.w, s.line, (size_t)p.w * 2); return 1; }
    if (d->y % s.f == 0) memset(s.sum, 0, (size_t)p.w * 6);
    for (int x = 0; x < p.w; ++x) {
        uint16_t *a = s.sum + x * 3;
        const uint16_t *c = s.line + x * s.f;
        for (int i = 0; i < s.f; ++i) { a[0] += c[i] >> 11; a[1] += (c[i] >> 5) & 63; a[2] += c[i] & 31; }
    }
    if (d->y % s.f == s.f - 1) {
        const int n = s.f * s.f;
        uint16_t *t = p.px + (size_t)y * p.w;
        for (int x = 0; x < p.w; ++x) {
            const uint16_t *a = s.sum + x * 3;
            t[x] = (uint16_t)(((a[0] + n / 2) / n) << 11 | ((a[1] + n / 2) / n) << 5 | (a[2] + n / 2) / n);
        }
    }
    return 1;
}
Photo loadPng(File &f, const String &path, int needW, int needH, size_t maxPx) {
    Photo r;
    const uint32_t t0 = millis();
    void *mem = heap_caps_malloc(sizeof(PNG), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) { r.err = "Speicher knapp"; return r; }
    PNG *png = new (mem) PNG();
    pngFile = &f;
    int w = 0, h = 0, k = 1;
    const int rc = png->open(path.c_str(), pngHandle, pngClose, pngRead, pngSeek, pngLine);
    if (rc != PNG_SUCCESS) r.err = rc == PNG_TOO_BIG ? "Bild zu breit" : "Kein lesbares PNG";
    else {
        w = origW = png->getWidth(); h = origH = png->getHeight();
        while (k < 30 && (size_t)(w / k) * (h / k) > maxPx) ++k;
        if (needW > 0) { // still covers the box it is shown in
            const float fit = min(1.f, min((float)needW / w, (float)needH / h));
            while (k < 30 && (float)(w / (k + 1)) >= w * fit && (float)(h / (k + 1)) >= h * fit) ++k;
        }
        const size_t two = ((size_t)w * 4 * max(1, png->getBpp() / 8) + 1) * 2; // both lines the decoder keeps
        if (png->isInterlaced()) r.err = "PNG-Art nicht lesbar";
        else if (two + 64 > PNG_MAX_BUFFERED_PIXELS) r.err = "Bild zu breit";
        else if (w / k < 2 || h / k < 2) r.err = "Bild zu klein";
        else {
            r.w = w / k; r.h = h / k;
            r.px = (uint16_t *)psAlloc((size_t)r.w * r.h * 2);
            PngSink s{png, &r, k, 0, (uint16_t *)psAlloc((size_t)w * 2 + 8), (uint16_t *)psAlloc((size_t)r.w * 6)};
            if (!r.px || !s.line || !s.sum) r.err = "Speicher knapp";
            else {
                memset(r.px, 0, (size_t)r.w * r.h * 2);
                if (png->decode(&s, 0) != PNG_SUCCESS) r.err = "Bild besch\xC3\xA4" "digt";
            }
            if (s.line) psFree(s.line);
            if (s.sum) psFree(s.sum);
            if (r.err && r.px) { psFree(r.px); r.px = nullptr; }
        }
        png->close();
    }
    png->~PNG();
    heap_caps_free(mem);
    Serial.printf("[Photo] %s %u B %dx%d /%d png %s %lu ms\n", path.c_str(), (unsigned)f.size(), w, h, k, r.px ? "ok" : r.err,
                  (unsigned long)(millis() - t0));
    return r;
}

// needW/needH > 0: smallest decode that still covers this box (fast, viewer);
// 0: as large as maxPx allows (crop screen, room to zoom).
Photo load(FS &fs, const String &path, int needW, int needH, size_t maxPx) {
    Photo r;
    if (&fs == &SD && !sdcardMounted) { r.err = "SD fehlt"; return r; }
    File f = fs.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); r.err = "Datei fehlt"; return r; }
    {
        String low = path; low.toLowerCase();
        if (low.endsWith(".png")) { r = loadPng(f, path, needW, needH, maxPx); f.close(); return r; }
    }
    const size_t size = f.size();
    const uint32_t t0 = millis();
    void *mem = nullptr;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > sizeof(JPEGDEC) + 16000)
        mem = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!mem) mem = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) { f.close(); r.err = "Speicher knapp"; return r; }
    JPEGDEC *j = new (mem) JPEGDEC();
    int w = 0, h = 0, shift = 0;
    if (!size) r.err = "Datei leer";
    else if (!j->open(&f, (int)size, closeCb, readCb, seekCb, draw)) r.err = "Kein lesbares JPG";
    else {
        w = origW = j->getWidth(); h = origH = j->getHeight();
        const int o = j->getOrientation(); // EXIF: 3 = 180, 6 = 90 clockwise, 8 = 270
        r.rot = o == 3 ? 2 : (o == 6 ? 1 : (o == 8 ? 3 : 0));
        const bool prog = r.prog = j->getJPEGType() == JPEG_MODE_PROGRESSIVE; // decoder gives 1/8 only
        const int nw = (r.rot & 1) ? needH : needW, nh = (r.rot & 1) ? needW : needH;
        if (prog) shift = 3;
        else {
            while (shift < 3 && (size_t)(w >> shift) * (h >> shift) > maxPx) ++shift;
            if (nw > 0) { // contain size on the target box
                const float k = min(1.f, min((float)nw / w, (float)nh / h));
                while (shift < 3 && (w >> (shift + 1)) >= w * k && (h >> (shift + 1)) >= h * k) ++shift;
            }
        }
        if (w <= 0 || h <= 0) r.err = "Bild beschädigt";
        else if ((size_t)(w >> shift) * (h >> shift) > maxPx) r.err = "Bild zu gross";
        else if ((w >> shift) < 2 || (h >> shift) < 2) r.err = "Bild zu klein";
        else {
            for (;;) { // little memory: one step smaller instead of refusing
                r.w = w >> shift; r.h = h >> shift;
                r.px = (uint16_t *)psAlloc((size_t)r.w * r.h * 2);
                if (r.px || prog || shift >= 3) break;
                ++shift;
            }
            if (!r.px) r.err = "Speicher knapp";
            else {
                memset(r.px, 0, (size_t)r.w * r.h * 2);
                target = {r.px, r.w, r.h};
                j->setPixelType(RGB565_LITTLE_ENDIAN);
                if (!j->decode(0, 0, shift ? 1 << shift : 0)) { psFree(r.px); r.px = nullptr; r.err = "Bild beschädigt"; }
                target = Target{};
            }
        }
        j->close();
    }
    j->~JPEGDEC();
    heap_caps_free(mem);
    f.close();
    Serial.printf("[Photo] %s %u B %dx%d /%d rot=%d %s %lu ms\n", path.c_str(), (unsigned)size, w, h, 1 << shift, r.rot,
                  r.px ? "ok" : (r.err ? r.err : "?"), (unsigned long)(millis() - t0));
    return r;
}

struct View { float cx = 0, cy = 0, k = 1; int rot = 0; }; // centre in source pixels, k = screen px per source px
void size(const Photo &p, int rot, int &w, int &h) { w = (rot & 1) ? p.h : p.w; h = (rot & 1) ? p.w : p.h; }
float containK(const Photo &p, int rot, int W, int H) { int w, h; size(p, rot, w, h); return min((float)W / w, (float)H / h); }
float coverK(const Photo &p, int rot, int W, int H) { int w, h; size(p, rot, w, h); return max((float)W / w, (float)H / h); }
// screen vector -> source vector (inverse of a clockwise rotation by rot * 90 degrees)
void toSource(int rot, float dx, float dy, float &sx, float &sy) {
    switch (rot & 3) {
        case 0: sx = dx; sy = dy; break;
        case 1: sx = dy; sy = -dx; break;
        case 2: sx = -dx; sy = -dy; break;
        default: sx = -dy; sy = dx; break;
    }
}
// Picture stays on screen: no gap where it is larger than the screen, centred where it is smaller.
// least > 0: own lower zoom limit (viewer: size of the plain picture), else the whole photo on the screen.
void clampK(const Photo &p, View &v, int W, int H, float least = 0) {
    const float lo = least > 0 ? least : containK(p, v.rot, W, H), hi = max(max(coverK(p, v.rot, W, H) * 4, 2.f), lo);
    v.k = constrain(v.k, lo, hi);
}
void clampView(const Photo &p, View &v, int W, int H, float least = 0) {
    clampK(p, v, W, H, least);
    const float hw = ((v.rot & 1) ? H : W) / v.k / 2, hh = ((v.rot & 1) ? W : H) / v.k / 2;
    v.cx = 2 * hw >= p.w ? p.w / 2.f : constrain(v.cx, hw, p.w - hw);
    v.cy = 2 * hh >= p.h ? p.h / 2.f : constrain(v.cy, hh, p.h - hh);
}
// Two fingers: zoom by f, what was under the point (x0, y0) lies under (x1, y1) afterwards.
void pinchView(const Photo &p, View &v, int W, int H, float f, float x0, float y0, float x1, float y1, float least = 0) {
    float sx, sy;
    toSource(v.rot, x0 - W / 2.f, y0 - H / 2.f, sx, sy);
    const float ax = v.cx + sx / v.k, ay = v.cy + sy / v.k;
    v.k *= f;
    clampK(p, v, W, H, least);
    toSource(v.rot, x1 - W / 2.f, y1 - H / 2.f, sx, sy);
    v.cx = ax - sx / v.k; v.cy = ay - sy / v.k;
    clampView(p, v, W, H, least);
}
// Same section of the picture in another decode of it (viewer: small copy -> larger photo).
View sameView(const Photo &a, const View &v, const Photo &b, int W, int H) {
    int aw, ah, bw, bh;
    size(a, v.rot, aw, ah); size(b, b.rot, bw, bh);
    View r; r.rot = b.rot; r.k = v.k * aw / bw;
    // way from the picture centre to the view centre in screen pixels (forward rotation = inverse of toSource)
    const float dx = (v.cx - a.w / 2.f) * v.k, dy = (v.cy - a.h / 2.f) * v.k;
    float sx, sy, tx, ty;
    toSource((4 - v.rot) & 3, dx, dy, sx, sy);
    toSource(r.rot, sx, sy, tx, ty);
    r.cx = b.w / 2.f + tx / r.k; r.cy = b.h / 2.f + ty / r.k;
    return r;
}
inline uint16_t bilinear(const Photo &p, int32_t u, int32_t v) { // 16.16, pixel centres at .5
    u -= 32768; v -= 32768;
    int x = u >> 16, y = v >> 16;
    int fx = (u >> 11) & 31, fy = (v >> 11) & 31;
    if (x < 0) { x = 0; fx = 0; }
    if (y < 0) { y = 0; fy = 0; }
    const int x1 = x + 1 < p.w ? x + 1 : p.w - 1, y1 = y + 1 < p.h ? y + 1 : p.h - 1;
    if (x >= p.w) x = p.w - 1;
    if (y >= p.h) y = p.h - 1;
    auto wide = [](uint32_t c) { return (c | (c << 16)) & 0x07E0F81Fu; };
    const uint32_t a = wide(p.px[(size_t)y * p.w + x]), b = wide(p.px[(size_t)y * p.w + x1]);
    const uint32_t c = wide(p.px[(size_t)y1 * p.w + x]), d = wide(p.px[(size_t)y1 * p.w + x1]);
    const uint32_t t = ((a * (32 - fx) + b * fx) >> 5) & 0x07E0F81Fu, m = ((c * (32 - fx) + d * fx) >> 5) & 0x07E0F81Fu;
    const uint32_t r = ((t * (32 - fy) + m * fy) >> 5) & 0x07E0F81Fu;
    return (uint16_t)(r | (r >> 16));
}
inline uint16_t avg(uint16_t a, uint16_t b) { return (uint16_t)((a & b) + (((a ^ b) & 0xF7DE) >> 1)); }
void render(const Photo &p, const View &v, uint16_t *dst, int W, int H, bool fine) {
    const float q = 65536.f / v.k;
    float ux, uy, vx, vy; // source step per screen x / per screen y
    toSource(v.rot, 1, 0, ux, uy);
    toSource(v.rot, 0, 1, vx, vy);
    const int32_t dux = (int32_t)lroundf(ux * q), duy = (int32_t)lroundf(uy * q);
    const int64_t u0 = (int64_t)(v.cx * 65536.f), w0 = (int64_t)(v.cy * 65536.f);
    const bool shrink = fine && v.k < 0.75f;
    const int32_t o = (int32_t)(q / 4);
    const int32_t maxU = p.w << 16, maxV = p.h << 16;
    if (!fine) { // finger moves: every second pixel and row, a quarter of the PSRAM reads
        for (int y = 0; y < H; y += 2) {
            const float sy = y + 1 - H / 2.f, sx = 1 - W / 2.f;
            int32_t u = (int32_t)(u0 + (int64_t)((ux * sx + vx * sy) * q)), w = (int32_t)(w0 + (int64_t)((uy * sx + vy * sy) * q));
            uint32_t *d = (uint32_t *)(dst + (size_t)y * W); // W is even (410 / 502)
            for (int x = 0; x < W / 2; ++x, u += 2 * dux, w += 2 * duy) {
                const uint32_t c = u < 0 || w < 0 || u >= maxU || w >= maxV ? 0 : p.px[(size_t)(w >> 16) * p.w + (u >> 16)];
                d[x] = c | (c << 16);
            }
            if (y + 1 < H) memcpy(dst + (size_t)(y + 1) * W, d, (size_t)W * 2);
        }
        return;
    }
    for (int y = 0; y < H; ++y) {
        const float sy = y + 0.5f - H / 2.f, sx = 0.5f - W / 2.f;
        int32_t u = (int32_t)(u0 + (int64_t)((ux * sx + vx * sy) * q)), w = (int32_t)(w0 + (int64_t)((uy * sx + vy * sy) * q));
        uint16_t *d = dst + (size_t)y * W;
        for (int x = 0; x < W; ++x, u += dux, w += duy) {
            if (u < 0 || w < 0 || u >= maxU || w >= maxV) { d[x] = 0; continue; }
            if (shrink) d[x] = avg(avg(bilinear(p, u - o, w - o), bilinear(p, u + o, w + o)), avg(bilinear(p, u + o, w - o), bilinear(p, u - o, w + o)));
            else d[x] = bilinear(p, u, w);
        }
    }
}
// Photo fitted into W x H (never enlarged) as a plain picture for the viewer.
UltraPics::Image fitted(const Photo &p, int W, int H) {
    UltraPics::Image r;
    View v; v.rot = p.rot; v.cx = p.w / 2.f; v.cy = p.h / 2.f;
    v.k = min(p.prog ? 8.f : 1.f, containK(p, v.rot, W, H)); // progressive JPG: only 1/8 decoded, show it in full size
    int w, h; size(p, v.rot, w, h);
    w = constrain((int)lroundf(w * v.k), 1, W); h = constrain((int)lroundf(h * v.k), 1, H);
    r.px = (uint16_t *)psAlloc((size_t)w * h * 2);
    if (!r.px) { r.err = "Speicher knapp"; return r; }
    r.w = w; r.h = h;
    render(p, v, r.px, w, h, v.k != 1.f);
    return r;
}
UltraPics::Image viewerImage(FS &fs, const String &path, int W, int H) {
    UltraPics::Image r;
    Photo p = load(fs, path, W, H, 2200 * 1000);
    if (!p.px) { r.err = p.err; return r; }
    if (!p.prog && !p.rot && p.w <= W && p.h <= H) { r.px = p.px; r.w = p.w; r.h = p.h; return r; } // 1:1, no copy
    r = fitted(p, W, H);
    release(p);
    return r;
}
// What Bruce drew (PNG, BMP, GIF) as a picture, so counter, X and crop work for these files too.
UltraPics::Image grabCanvas(int W, int H) {
    UltraPics::Image r;
    auto *cv = static_cast<Arduino_Canvas *>(tft.native());
    r.px = cv && cv->getFramebuffer() ? (uint16_t *)psAlloc((size_t)W * H * 2) : nullptr;
    if (!r.px) { r.err = "Speicher knapp"; return r; }
    r.w = W; r.h = H;
    GuitionCanvasGuard lock(false);
    const uint16_t *fb = cv->getFramebuffer();
    constexpr int S = TFT_HEIGHT, R = TFT_WIDTH; // stored 410 px per row, 502 rows
    const int rot = tft.getRotation() & 3;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t at = rot == 3 ? (size_t)y * S + x : rot == 1 ? (size_t)(R - 1 - y) * S + (S - 1 - x)
                            : rot == 0 ? (size_t)x * S + (S - 1 - y) : (size_t)(R - 1 - x) * S + y;
            r.px[(size_t)y * W + x] = fb[at];
        }
    return r;
}

bool jpgOut(void *arg, const uint8_t *data, size_t len) { return ((File *)arg)->write(data, len) == len; }
// Writes px (W x H) as a new JPG; returns the file name or "".
String save(const uint16_t *px, int W, int H, const char *dir, const String &source) {
    String stem = source.substring(source.lastIndexOf('/') + 1);
    const int dot = stem.lastIndexOf('.');
    if (dot > 0) stem = stem.substring(0, dot);
    if (stem.length() > 24) { // cut at a UTF-8 character start
        int n = 24;
        while (n > 0 && ((uint8_t)stem[n] & 0xC0) == 0x80) --n;
        stem = stem.substring(0, n);
    }
    if (stem.startsWith(".")) stem = "bild" + stem;
    String name = stem + "-uhr.jpg";
    for (int i = 2; SD.exists(String(dir) + "/" + name) && i < 100; ++i) name = stem + "-uhr" + String(i) + ".jpg";
    if (!UltraPics::safeName(name.c_str()) || SD.exists(String(dir) + "/" + name)) return "";
    const String tmp = String(dir) + "/~liri.tmp", path = String(dir) + "/" + name;
    SD.remove(tmp);
    File f = SD.open(tmp, FILE_WRITE);
    bool ok = (bool)f;
    if (ok) ok = UltraJpg::encode(px, W, H, 92, jpgOut, &f);
    size_t bytes = 0;
    if (f) { f.flush(); bytes = f.size(); f.close(); }
    if (ok) { // same decoder as the dial: only a file it can read is used
        UltraPics::Image chk = loadFs(SD, tmp, UltraPics::kMaxSide, UltraPics::kMaxSide);
        ok = chk.px && chk.w == W && chk.h == H;
        if (!ok) Serial.printf("[Photo] check: %s %dx%d\n", chk.err ? chk.err : "-", chk.w, chk.h);
        if (chk.px) psFree(chk.px);
    }
    if (ok) ok = SD.rename(tmp, path);
    if (!ok) SD.remove(tmp);
    Serial.printf("[Photo] save %s %u B %s\n", path.c_str(), (unsigned)bytes, ok ? "ok" : "failed");
    return ok ? name : String();
}

View firstView(const Photo &p, int W, int H) {
    View v; v.rot = p.rot; v.cx = p.w / 2.f; v.cy = p.h / 2.f; v.k = coverK(p, v.rot, W, H);
    clampView(p, v, W, H);
    return v;
}
// Crop screen. false = closed without choice; true = out holds W x H pixels. v keeps the selection.
bool crop(Photo &p, View &v, int W, int H, bool start, UltraPics::Image &out) {
    if (!UltraOv::begin(W, H)) { displayError("Speicher knapp", true); return false; }
    const bool wide = W > H;
    const int by = H - UltraOv::kTop - UltraOv::kBtn, bh = UltraOv::kBtn;
    const UltraOv::Box turn{wide ? 96 : 64, by, wide ? 98 : 90, bh}, fit{wide ? 202 : 162, by, wide ? 98 : 86, bh},
        ok{wide ? 308 : 256, by, wide ? 98 : 90, bh};
    const std::vector<Option> snap = {{"Drehen", []() {}}, {"Grösse", []() {}}, {"Fertig", []() {}}, {"Abbrechen", []() {}}};
    ultraPublish(snap, "Ausschnitt", 0);
    bool draw = true, fine = true, done = false, take = false, moving = false;
    int n = 0, x1 = 0, y1 = 0, px = 0, py = 0; // gesture state
    bool moved = false, multi = false;
    UltraPinch pinch; float mx = 0, my = 0, pinchK = 0; // mx, my = last point between two fingers
    uint32_t lastTapMs = 0; int lastTapX = 0, lastTapY = 0; // double-tap on the picture = zoom right out
    uint32_t renderMs = 0, frames = 0, moveMs = 0, moves = 0;
    inputLock(); ultraRawMode = true; inputUnlock();
    auto isFull = [&]() { return v.k > containK(p, v.rot, W, H) * 1.01f; };
    while (!done && !ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) draw = fine = true;
        if (isSleeping || isScreenOff) { draw = fine = true; delay(25); continue; }
        if (draw) {
            const uint32_t t0 = millis();
            render(p, v, UltraOv::s.px, W, H, fine);
            if (!moving) { // free view while a finger moves the picture
                UltraOv::drawClose();
                UltraOv::drawCount(start ? "Startbild" : "Zifferblatt");
                UltraOv::pill(turn); UltraOv::label(turn, "Drehen");
                UltraOv::pill(fit); UltraOv::label(fit, isFull() ? "Ganz" : "Füllen");
                UltraOv::pill(ok, SparkUI::menu().accent, 255); UltraOv::labelOn(ok, "Fertig", SparkUI::menu().accent);
            }
            UltraOv::show();
            if (moving) { moveMs += millis() - t0; ++moves; }
            else { renderMs += millis() - t0; ++frames; }
            draw = false;
        }
        int act = -1;
        bool esc = false;
        inputLock();
        if (EscPress) esc = true;
        if (forceMenuOption >= 0) { act = forceMenuOption; forceMenuOption = -1; }
        EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; NextPress = false; PrevPress = false;
        AnyKeyPress = false;
        inputUnlock();
        if (esc) break;
        UltraRawEvent ev;
        while (act < 0 && ultraRawPop(ev)) {
            const int nn = ev.n, a = ev.x[0], b = ev.y[0], c = ev.x[1], d = ev.y[1];
            if (nn && !n) { px = a; py = b; moved = false; multi = nn > 1; } // two fingers are never a tap
            if (nn == 2) { // pinch: the point between the fingers stays under them, short dropouts are bridged
                if (pinch.begins(ev.at)) { mx = (a + c) / 2.f; my = (b + d) / 2.f; pinchK = v.k; }
                pinchView(p, v, W, H, pinch.step(hypotf(c - a, d - b), ev.at), mx, my, (a + c) / 2.f, (b + d) / 2.f);
                mx = (a + c) / 2.f; my = (b + d) / 2.f;
                moved = multi = moving = draw = true; fine = false;
            } else if (nn == 1 && n == 1 && !multi) {
                if (!moved && max(abs(a - px), abs(b - py)) >= 10) moved = true;
                if (moved) {
                    float dx, dy;
                    toSource(v.rot, a - x1, b - y1, dx, dy);
                    v.cx -= dx / v.k; v.cy -= dy / v.k;
                    clampView(p, v, W, H);
                    moving = draw = true; fine = false;
                }
            } else if (!nn && n) {
                if (moved || multi) {
                    moving = false; draw = fine = true;
                    if (multi) Serial.printf("[Photo] pinch k %.3f -> %.3f, last %.0f px, held %u\n", pinchK, v.k, pinch.last, pinch.held);
                }
                else if (UltraOv::closeHit(px, py)) act = 3;
                else if (turn.hit(px, py, 3)) act = 0;
                else if (fit.hit(px, py, 3)) act = 1;
                else if (ok.hit(px, py, 3)) act = 2;
                else { // clean tap on the picture: a double-tap zooms right out to the whole image
                    const uint32_t nowMs = millis();
                    if (nowMs - lastTapMs < 350 && abs(px - lastTapX) < 40 && abs(py - lastTapY) < 40) {
                        v.k = 0; clampView(p, v, W, H); draw = fine = true; lastTapMs = 0;
                        ultraHapticTick(); Serial.printf("[Photo] doubletap -> whole image\n");
                    } else { lastTapMs = nowMs; lastTapX = px; lastTapY = py; }
                }
                if (act >= 0) ultraHapticTick();
            }
            if (nn < 2) pinch.lost(ev.at);
            n = nn;
            if (nn) { x1 = a; y1 = b; }
        }
        if (act == 0) { const bool full = isFull(); v.rot = (v.rot + 1) & 3; v.k = full ? max(v.k, coverK(p, v.rot, W, H)) : 0; clampView(p, v, W, H); draw = fine = true; }
        else if (act == 1) { v.k = isFull() ? 0 : coverK(p, v.rot, W, H); v.cx = p.w / 2.f; v.cy = p.h / 2.f; clampView(p, v, W, H); draw = fine = true; }
        else if (act == 2) {
            out.px = (uint16_t *)psAlloc((size_t)W * H * 2);
            if (out.px) done = take = true;
            else { // stay here, the selection is kept
                inputLock(); ultraRawMode = false; inputUnlock();
                displayError("Speicher knapp", true);
                inputLock(); ultraRawMode = true; inputUnlock();
                ultraPublish(snap, "Ausschnitt", 0);
                draw = fine = true;
            }
        }
        else if (act == 3) done = true;
        if (act >= 0) Serial.printf("[Photo] crop act=%d rot=%d k=%.3f c=%.0f,%.0f\n", act, v.rot, v.k, v.cx, v.cy);
        if (!draw) delay(8);
    }
    if (moving || multi) Serial.printf("[Photo] crop end while moving\n");
    Serial.printf("[Photo] crop %s rot=%d k=%.3f c=%.0f,%.0f frames=%lu avg=%lu ms, moving=%lu avg=%lu ms\n", take ? "ok" : "abbruch", v.rot, v.k,
                  v.cx, v.cy, (unsigned long)frames, (unsigned long)(frames ? renderMs / frames : 0), (unsigned long)moves, (unsigned long)(moves ? moveMs / moves : 0));
    inputLock(); ultraRawMode = false; inputUnlock();
    ultraHideMenu();
    if (take) { out.w = W; out.h = H; render(p, v, out.px, W, H, true); }
    return take;
}
} // namespace UltraPhoto
