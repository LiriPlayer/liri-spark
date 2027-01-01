#pragma once
// E5/E6 · neue Zifferblaetter (aktiv + Ruheuhr) nach Codex-Schriftprobe 22.12.2026.
// Reines C++ ohne Arduino: zeichnet in einen RGB565-Puffer (logische Ausrichtung W x H).
// Wird auch am PC uebersetzt (vorbereitung/liri-spark/menue-design/e5/pc) -> gleiche Pixel.
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

namespace UltraFaceTypes {
struct G { uint16_t cp; int16_t x, y; uint16_t w, h; uint16_t adv4; uint32_t off; };
struct Font { const G *g; uint16_t n; const int16_t *kern; uint16_t nk; uint8_t size; uint16_t weight; };
struct Digits { const G *g; int16_t slot[4]; };
enum Kind : uint8_t { K_End, K_Digits, K_Text, K_Icon, K_Keycap, K_Pill };
// role: 0 rgb literal, 1 accent, 2 secondary, 3 DIM-Mischfarbe (accent 45 % + weiss)
struct El { uint8_t kind, role, id, sub; int16_t x, y, a, b, c; uint16_t rgb; uint8_t op; int16_t maxw; };
}
#include "ultra_face_data.h"
#include "ultra_type.h"
namespace UltraDim {
struct Mask { int16_t x, y, w, h; uint32_t len; const uint8_t *rle; };
extern const Mask hoch[7];
extern const Mask quer[7];
}

namespace UltraFace {
using namespace UltraFaceTypes;
// Grosse Hilfspuffer: auf der Uhr aus dem PSRAM (Firmware setzt alloc), am PC malloc.
inline void *(*&allocHook())(size_t) { static void *(*f)(size_t) = malloc; return f; }
enum Style : uint8_t { Lirifee, Horizont, Orbit, Flux, Nova };

struct State {
    bool landscape = false, dim = false, timer = false, pressed = false, h12 = false, pm = false;
    uint8_t style = Lirifee;   // Zeitlage/Schrift
    uint8_t motif = 0;         // DIM: 0 keins/Schwarz, 1..7 = UltraDim-Maske (classic, moonfairy, spark, horizon, orbit, flux, nova)
    int hour = 20, minute = 48, battery = 92;
    const char *date = "Mo \267 21. Dez";   // Latin-1
    const char *task = nullptr;              // laufende Sitzung "Timer \267 04:28"
    bool mail = false;                       // B4: task = neue Nachrichten -> Umschlag statt Uhr
    // Farben RGB565
    uint16_t accent = 0xfd6b, secondary = 0xfe92, active = 0x4983;
    // Persoenliche Farben (0xffffffff = Thema/Auto)
    int32_t digits = -1, colon = -1, date_ink = -1, charge = -1;
};

struct Fb {
    uint16_t *px; int w, h;
    inline void blend(int x, int y, uint16_t c, int a) {   // a 0..255
        if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h || a <= 0) return;
        uint16_t &d = px[y * w + x];
        if (a >= 255) { d = c; return; }
        const int r = ((c >> 11) * a + (d >> 11) * (255 - a) + 127) / 255;
        const int g = (((c >> 5) & 63) * a + ((d >> 5) & 63) * (255 - a) + 127) / 255;
        const int b = ((c & 31) * a + (d & 31) * (255 - a) + 127) / 255;
        d = (uint16_t)((r << 11) | (g << 5) | b);
    }
};

inline uint16_t rgb565(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }
inline int ch(uint16_t c, int k) { return k == 0 ? (c >> 11) * 255 / 31 : k == 1 ? ((c >> 5) & 63) * 255 / 63 : (c & 31) * 255 / 31; }
inline uint16_t mix(uint16_t a, uint16_t b, float t) {   // t = Anteil b
    return rgb565((int)lroundf(ch(a, 0) * (1 - t) + ch(b, 0) * t), (int)lroundf(ch(a, 1) * (1 - t) + ch(b, 1) * t),
                  (int)lroundf(ch(a, 2) * (1 - t) + ch(b, 2) * t));
}
inline float luma(uint16_t c) { return (0.2126f * ch(c, 0) + 0.7152f * ch(c, 1) + 0.0722f * ch(c, 2)) / 255.f; }

// --- Glyphen (4-Bit-RLE, Laeufe ueber Zeilenenden) ---
inline void glyph(Fb &fb, const G &g, int ox, int oy, uint16_t c, int op) {
    const uint8_t *p = UltraType::runs(g);
    const int n = g.w * g.h;
    int i = 0;
    while (i < n) {
        const uint8_t b = *p++;
        const int a = b >> 4, len = (b & 15) + 1;
        if (a) {
            const int aa = a * 17 * op / 255;
            for (int k = 0; k < len; ++k) fb.blend(ox + g.x + (i + k) % g.w, oy + g.y + (i + k) / g.w, c, aa);
        }
        i += len;
    }
}
inline const G *find(const Font &f, uint16_t cp) {
    int lo = 0, hi = f.n - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (f.g[m].cp == cp) return &f.g[m];
        if (f.g[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return nullptr;
}
inline int kern(const Font &f, uint16_t a, uint16_t b) {
    int lo = 0, hi = f.nk - 1;
    const uint32_t key = (uint32_t)a << 16 | b;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        const uint32_t k = (uint32_t)f.kern[m * 3] << 16 | (uint16_t)f.kern[m * 3 + 1];
        if (k == key) return f.kern[m * 3 + 2];
        if (k < key) lo = m + 1; else hi = m - 1;
    }
    return 0;
}
inline uint16_t upper(uint8_t c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c == 0xe4 || c == 0xf6 || c == 0xfc || c == 0xe9 || c == 0xe8 || c == 0xe0) return c - 32;
    return c;
}
inline uint16_t cpOf(uint8_t c, bool caps) {
    const uint16_t u = caps ? upper(c) : c;
    return u;
}
// M2: Latin-1 as before, plus UTF-8 umlauts (tool names like «Mesh hören»); moves p to the last byte read
inline uint8_t latin(const uint8_t *&p) {
    if ((*p == 0xc2 || *p == 0xc3) && (p[1] & 0xc0) == 0x80) { const uint8_t hi = *p++; return hi == 0xc3 ? *p + 0x40 : *p; }
    return *p;
}
// Breite in 1/4 px (inkl. Laufweite nach jedem Zeichen wie CSS letter-spacing)
inline int measure4(const Font &f, const char *s, int track4, bool caps) {
    int w = 0; uint16_t prev = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p; ++p) {
        const uint16_t cp = cpOf(latin(p), caps);
        const G *g = find(f, cp);
        if (!g) g = find(f, '?');
        if (prev) w += kern(f, prev, cp);
        w += g->adv4 + track4; prev = cp;
    }
    return w;
}
inline void text(Fb &fb, const Font &f, const char *s, int x4, int base, int track4, bool caps, uint16_t c, int op, int maxw4 = 0) {
    uint16_t prev = 0; const int start = x4;
    for (const uint8_t *p = (const uint8_t *)s; *p; ++p) {
        const uint16_t cp = cpOf(latin(p), caps);
        const G *g = find(f, cp);
        if (!g) g = find(f, '?');
        if (prev) x4 += kern(f, prev, cp);
        if (maxw4 && x4 + g->adv4 - start > maxw4) break;
        if (g->w) glyph(fb, *g, (x4 + 2) >> 2, base, c, op);
        x4 += g->adv4 + track4; prev = cp;
    }
}

// --- Flaechen mit Kantenglaettung ---
inline float rrCover(float px, float py, float x, float y, float w, float h, float r) {
    // Abstand zum abgerundeten Rechteck (Pixelmitte), Abdeckung 0..1
    const float cx = px + 0.5f, cy = py + 0.5f;
    const float qx = fabsf(cx - (x + w / 2)) - (w / 2 - r), qy = fabsf(cy - (y + h / 2)) - (h / 2 - r);
    const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    const float d = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - r;
    const float a = 0.5f - d;
    return a < 0 ? 0 : a > 1 ? 1 : a;
}
inline void fillRR(Fb &fb, float x, float y, float w, float h, float r, uint16_t c, int op) {
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); ++py)
        for (int px = (int)floorf(x); px < (int)ceilf(x + w); ++px) {
            const float a = rrCover(px, py, x, y, w, h, r);
            if (a > 0) fb.blend(px, py, c, (int)lroundf(a * op));
        }
}
inline void ringRR(Fb &fb, float x, float y, float w, float h, float r, uint16_t c, int op) {   // Innenlinie 1 px
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); ++py)
        for (int px = (int)floorf(x); px < (int)ceilf(x + w); ++px) {
            const float a = rrCover(px, py, x, y, w, h, r) - rrCover(px, py, x + 1, y + 1, w - 2, h - 2, r - 1);
            if (a > 0) fb.blend(px, py, c, (int)lroundf(a * op));
        }
}
inline void disc(Fb &fb, float cx, float cy, float r, uint16_t c, int op) { fillRR(fb, cx - r, cy - r, 2 * r, 2 * r, r, c, op); }

// Linienzug mit runder Kappe: Abdeckung = max je Pixel (kleiner Puffer, keine Doppeldeckung)
struct Pt { float x, y; };
inline void strokePts(Fb &fb, const Pt *p, int n, float width, uint16_t c0, uint16_t c1, int op) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; ++i) { x0 = fminf(x0, p[i].x); y0 = fminf(y0, p[i].y); x1 = fmaxf(x1, p[i].x); y1 = fmaxf(y1, p[i].y); }
    const float hw = width / 2;
    const int bx = (int)floorf(x0 - hw - 1), by = (int)floorf(y0 - hw - 1);
    const int bw = (int)ceilf(x1 + hw + 1) - bx, bh = (int)ceilf(y1 + hw + 1) - by;
    constexpr int kMax = 100000;
    if (bw <= 0 || bh <= 0 || bw * bh > kMax) return;
    static uint8_t *cov = nullptr, *pos = nullptr;
    if (!cov) { cov = (uint8_t *)allocHook()(kMax); pos = (uint8_t *)allocHook()(kMax); }
    if (!cov || !pos) return;   // ohne Puffer kein Bogen, Zeit bleibt
    memset(cov, 0, bw * bh);
    for (int i = 0; i < n; ++i) {
        const int sx = (int)floorf(p[i].x - hw - 1), sy = (int)floorf(p[i].y - hw - 1);
        for (int yy = sy; yy <= sy + (int)(2 * hw + 3); ++yy)
            for (int xx = sx; xx <= sx + (int)(2 * hw + 3); ++xx) {
                const float dx = xx + 0.5f - p[i].x, dy = yy + 0.5f - p[i].y;
                float a = hw + 0.5f - sqrtf(dx * dx + dy * dy);
                if (a <= 0) continue;
                if (a > 1) a = 1;
                const int k = (yy - by) * bw + (xx - bx);
                if (k < 0 || k >= bw * bh) continue;
                const uint8_t v = (uint8_t)lroundf(a * 255);
                if (v > cov[k]) { cov[k] = v; pos[k] = (uint8_t)(i * 255 / (n > 1 ? n - 1 : 1)); }
            }
    }
    for (int yy = 0; yy < bh; ++yy)
        for (int xx = 0; xx < bw; ++xx) {
            const int k = yy * bw + xx;
            if (cov[k]) fb.blend(bx + xx, by + yy, c0 == c1 ? c0 : mix(c0, c1, pos[k] / 255.f), cov[k] * op / 255);
        }
}

// Gemeinsamer Punktpuffer fuer orbitArc/orbitDim (laufen nie gleichzeitig): aus PSRAM statt 2x static,
// spart ~26 KB internen Heap (Befund heap-E5). Bei Fehlschlag wird der Bogen weggelassen, die Zeit bleibt.
static constexpr int kOrbitPts = 904;   // max. 903 Punkte (hoch 100 % = 903, quer N = 900 + Start)
inline Pt *orbitBuf() {
    static Pt *buf = nullptr;
    if (!buf) buf = (Pt *)allocHook()(kOrbitPts * sizeof(Pt));
    return buf;
}

// Orbit-Akkubogen (aktiv). Hoch: Kreis r 187 um (205,213), Start 201 Grad, volle Laenge 450 px.
// Quer: Bezier M54 104 Q251 -50 448 104, Fortschritt ueber Bogenlaenge.
inline void orbitArc(Fb &fb, bool landscape, int battery, uint16_t accent, uint16_t start, int dx, int dy) {
    const int pct = battery < 0 ? 0 : battery > 100 ? 100 : battery;
    if (!pct) return;
    Pt *pts = orbitBuf();
    if (!pts) return;   // ohne Puffer kein Bogen, Zeit bleibt
    int n = 0;
    if (!landscape) {
        const float r = 187, a0 = 201 * 3.14159265f / 180, span = 450.f * pct / 100 / r;
        const int steps = (int)(450.f * pct / 100 * 2) + 2;
        for (int i = 0; i <= steps && n < kOrbitPts; ++i) {
            const float a = a0 + span * i / steps;
            pts[n++] = {205 + dx + r * cosf(a), 213 + dy + r * sinf(a)};
        }
        // Farbverlauf entlang des Bogens (Vorlage 'line': Auswahlfarbe -> hell), Breite 6
        strokePts(fb, pts, n, 6, start, mix(accent, 0xffff, 0.75f), 255);
        const Pt e = pts[n - 1];
        for (int k = 30; k > 5; k -= 2) disc(fb, e.x, e.y, (float)k, accent, (int)(10 + (30 - k) * 1.2f));   // Glanz
        disc(fb, e.x, e.y, 5, 0xffff, 255);
    } else {
        // Bogenlaenge der Bezierkurve in zwei Durchlaeufen (ohne acc-Tabelle, spart int. Heap)
        const float P0x = 54, P0y = 104, Cx = 251, Cy = -50, P2x = 448, P2y = 104;
        const int N = 900;
        float len = 0, px = P0x, py = P0y;   // Durchlauf 1: Gesamtlaenge
        for (int i = 1; i <= N; ++i) {
            const float t = (float)i / N, u = 1 - t;
            const float x = u * u * P0x + 2 * u * t * Cx + t * t * P2x, y = u * u * P0y + 2 * u * t * Cy + t * t * P2y;
            len += sqrtf((x - px) * (x - px) + (y - py) * (y - py)); px = x; py = y;
        }
        const float want = len * pct / 100;
        float run = 0; px = P0x; py = P0y;   // Durchlauf 2: Punkte bis zur Ziel-Bogenlaenge
        pts[n++] = {P0x + dx, P0y + dy};      // i = 0 (acc[0] = 0 <= want)
        for (int i = 1; i <= N && n < kOrbitPts; ++i) {
            const float t = (float)i / N, u = 1 - t;
            const float x = u * u * P0x + 2 * u * t * Cx + t * t * P2x, y = u * u * P0y + 2 * u * t * Cy + t * t * P2y;
            run += sqrtf((x - px) * (x - px) + (y - py) * (y - py)); px = x; py = y;
            if (run > want) break;
            pts[n++] = {x + dx, y + dy};
        }
        if (n < 2) return;
        strokePts(fb, pts, n, 5, accent, accent, 255);
        disc(fb, pts[n - 1].x, pts[n - 1].y, 4.6f, 0xffff, 255);
    }
}

// E5e (Codex-Befund Orbit-DIM): Fortschrittslinie 2 px + Endpunkt r 5 im Akzent 46 % ueber dem Grundbogen der Maske.
// Geometrie aus Schriftprobe dim-orbit gemessen: hoch Kreis um (204.5,229.3) r 181 ab 205.9 Grad, 100 % = 124.7 Grad (Endpunkt bei 92 % gemessen),
// quer gleiche Bezierkurve wie aktiv (M54 104 Q251 -50 448 104). Ohne gueltigen Akkustand nur der Grundbogen.
inline void orbitDim(Fb &fb, bool landscape, int battery, uint16_t accent, int dx, int dy) {
    if (battery <= 0) return;
    const int pct = battery > 100 ? 100 : battery;
    Pt *pts = orbitBuf();
    if (!pts) return;   // ohne Puffer kein Bogen, Grundmaske bleibt
    int n = 0;
    if (!landscape) {
        const float r = 181, a0 = 205.9f * 3.14159265f / 180, span = 124.7f * 3.14159265f / 180 * pct / 100;
        const int steps = (int)(r * span * 2) + 2;
        for (int i = 0; i <= steps && n < kOrbitPts; ++i) {
            const float a = a0 + span * i / steps;
            pts[n++] = {204.5f + dx + r * cosf(a), 229.3f + dy + r * sinf(a)};
        }
    } else {
        const float P0x = 54, P0y = 104, Cx = 251, Cy = -50, P2x = 448, P2y = 104;
        const int N = 900;
        float len = 0, px = P0x, py = P0y;   // Durchlauf 1: Gesamtlaenge
        for (int i = 1; i <= N; ++i) {
            const float t = (float)i / N, u = 1 - t;
            const float x = u * u * P0x + 2 * u * t * Cx + t * t * P2x, y = u * u * P0y + 2 * u * t * Cy + t * t * P2y;
            len += sqrtf((x - px) * (x - px) + (y - py) * (y - py)); px = x; py = y;
        }
        const float want = len * pct / 100;
        float run = 0; px = P0x; py = P0y;   // Durchlauf 2: Punkte bis zur Ziel-Bogenlaenge
        pts[n++] = {P0x + dx, P0y + dy};      // i = 0 (acc[0] = 0 <= want)
        for (int i = 1; i <= N && n < kOrbitPts; ++i) {
            const float t = (float)i / N, u = 1 - t;
            const float x = u * u * P0x + 2 * u * t * Cx + t * t * P2x, y = u * u * P0y + 2 * u * t * Cy + t * t * P2y;
            run += sqrtf((x - px) * (x - px) + (y - py) * (y - py)); px = x; py = y;
            if (run > want) break;
            pts[n++] = {x + dx, y + dy};
        }
    }
    if (n < 2) return;
    const uint16_t c = mix(0, accent, 0.46f);
    strokePts(fb, pts, n, 2, c, c, 255);
    disc(fb, pts[n - 1].x, pts[n - 1].y, 5, c, 255);
}

inline void dimMask(Fb &fb, int motif, bool landscape, uint16_t accent, int dx, int dy) {
    if (motif < 1 || motif > 7) return;
    const UltraDim::Mask &m = (landscape ? UltraDim::quer : UltraDim::hoch)[motif - 1];
    uint16_t shade[16];
    for (int a = 0; a < 16; ++a)   // README: je Kanal round(Akzent * a / 15) auf Schwarz
        shade[a] = rgb565((ch(accent, 0) * a + 7) / 15, (ch(accent, 1) * a + 7) / 15, (ch(accent, 2) * a + 7) / 15);
    uint32_t i = 0;
    for (int y = 0; y < m.h; ++y) {
        int x = 0;
        while (x < m.w && i < m.len) {
            const uint8_t b = m.rle[i++];
            const int a = b >> 4, n = (b & 15) + 1;
            if (a) for (int k = 0; k < n; ++k) {
                const int X = m.x + x + k + dx, Y = m.y + y + dy;
                if ((unsigned)X < (unsigned)fb.w && (unsigned)Y < (unsigned)fb.h) fb.px[Y * fb.w + X] = shade[a];
            }
            x += n;
        }
    }
}

inline const Digits &digitSet(const State &s) {
    const int k = s.style == Orbit ? 1 : s.style == Flux ? 2 : s.style == Nova ? 3 : 0;
    return UltraType::digits(k,s.landscape);
}

inline void drawDigits(Fb &fb, const State &s, const El &e, int dx, int dy) {
    const Digits &d = digitSet(s);
    const bool path = s.style == Flux || s.style == Nova;
    const int op = e.op;
    uint16_t hours, minutes, dots;
    const uint16_t themeInk = e.role == 3 ? mix(s.accent, 0xffff, 0.55f) : e.rgb;
    hours = s.digits >= 0 ? (uint16_t)s.digits : themeInk;
    // Quer-Ruheuhr: alle Ziffern in der Mischfarbe (Vorlage), sonst Flux/Nova-Minuten im Akzent
    const bool flat = !path || (s.dim && s.landscape) || s.digits >= 0;
    minutes = flat ? hours : s.accent;
    // S16 (Codex-Abnahme S8, 3.3): Auto behält die Stilfarbe, auch bei eigener Ziffernfarbe.
    dots = s.colon >= 0 ? (uint16_t)s.colon : path && !(s.dim && s.landscape) ? s.accent : themeInk;
    char t[5];
    snprintf(t, sizeof t, "%02d%02d", s.hour % 100, s.minute % 100);
    // Persoenliche dunkle Farbe: heller 2-px-Rand #F6F8FC fuer Lesbarkeit (Codex-Entscheid 1, 22.12.).
    // E5e: je Element nach dessen eigener Farbe (Ziffern / Doppelpunkt getrennt); Themenvorgabe ohne Rand.
    const bool haloDigits = s.digits >= 0 && luma(hours) < 0.3f;
    const bool haloColon = s.colon >= 0 && luma(dots) < 0.3f;
    const uint16_t haloC = 0xf7df;
    const int ox = e.x + dx, oy = e.y + dy;
    for (int pass = (haloDigits || haloColon) ? 0 : 1; pass < 2; ++pass) {
        for (int i = 0; i < 4; ++i) {
            const G &g = d.g[t[i] - '0'];
            const uint16_t c = i < 2 ? hours : minutes;
            if (!pass) { if (haloDigits) for (int k = 0; k < 4; ++k) glyph(fb, g, ox + d.slot[i] + (k == 0 ? -2 : k == 1 ? 2 : 0), oy + (k == 2 ? -2 : k == 3 ? 2 : 0), haloC, op); }
            else glyph(fb, g, ox + d.slot[i], oy, c, s.dim && haloDigits ? 255 : op);
        }
        const G &cg = d.g[10];
        if (!pass) { if (haloColon) for (int k = 0; k < 4; ++k) glyph(fb, cg, ox + (k == 0 ? -2 : k == 1 ? 2 : 0), oy + (k == 2 ? -2 : k == 3 ? 2 : 0), haloC, op); }
        else glyph(fb, cg, ox, oy, dots, s.dim && haloColon ? 255 : op);
    }
}

inline uint16_t roleColor(const State &s, const El &e) {
    switch (e.role) {
        case 1: return s.accent;
        case 2: return s.secondary;
        case 3: return mix(s.accent, 0xffff, 0.55f);
        default: return e.rgb;
    }
}

// Tippflaeche des Menueknopfs (fuer Treffer), aus der Zeichnung abgeleitet
struct Rect { int x, y, w, h; bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };
inline const El *layout(const State &s) {
    return UltraFaceData::layouts[s.landscape ? 1 : 0][s.style > Nova ? 0 : s.style][(s.dim ? 2 : 0) + (s.task ? 1 : 0)];
}
inline Rect menuRect(const State &s) {
    for (const El *e = layout(s); e->kind != K_End; ++e)
        if (e->kind == K_Keycap) {
            const int tw = e->a >= 120 ? 160 : e->a + 4;
            return {e->x - (tw - e->a) / 2, e->y - (64 - e->b) / 2, tw, 64};
        }
    return {0, 0, 0, 0};
}
inline Rect taskRect(const State &s) {
    for (const El *e = layout(s); e->kind != K_End; ++e)
        if (e->kind == K_Pill) return {e->x, e->y, e->a, e->b};
    return {0, 0, 0, 0};
}

// Ruheuhr hoch: das Motiv (nicht der Zifferblattstil) bestimmt die Lage von Zeit/Datum/Status, sonst liegt
// Text auf dem Motiv (Codex-Abnahme S8, 2.2). Werte = Oberkanten der Layoutfelder.
struct DimPos { int16_t time, date, status; };
inline DimPos dimPos(int motif) {
    if (motif == 4 || motif == 6) return {124, 267, 407};   // Horizont, Flux
    if (motif == 7) return {164, 310, 421};                 // Nova
    return {164, 310, 375};
}
// Status passend machen: zuerst den Namen mit ".." kuerzen, Zeit/Wert nach dem Punkt ganz lassen (3.1).
inline const char *fitTask(const Font &f, const char *s, char *out, size_t cap, int max4, int track4, bool caps) {
    if (!max4 || measure4(f, s, track4, caps) <= max4) return s;
    const char *tail = strstr(s, " \267 ");
    for (int pass = tail ? 0 : 1; pass < 2; ++pass) {       // Durchlauf 2: Wert selbst zu lang -> nur Name
        const char *end = pass ? "" : tail;
        size_t n = tail ? (size_t)(tail - s) : strlen(s);
        if (pass) { snprintf(out, cap, "%.*s", (int)n, s); if (measure4(f, out, track4, caps) <= max4) return out; }
        while (n > 1) {
            --n;
            size_t m = n; while (m > 1 && s[m - 1] == ' ') --m;
            snprintf(out, cap, "%.*s..%s", (int)m, s, end);
            if (measure4(f, out, track4, caps) <= max4) return out;
        }
    }
    return out;
}

// B4: Briefumschlag in der Flaeche des Sitzungssymbols
inline void envelope(Fb &fb, float x, float y, float w, float h, uint16_t c, int op) {
    const float eh = roundf(h * 0.74f), ey = y + roundf((h - eh) / 2), t = w >= 24 ? 2.4f : 2.f;
    Pt p[96]; int n = 0;
    auto line = [&](float ax, float ay, float bx, float by) {
        for (int i = 0; i < 16; ++i) p[n++] = {ax + (bx - ax) * i / 15, ay + (by - ay) * i / 15};
    };
    const float l = x + t / 2, r = x + w - t / 2, o = ey + t / 2, u = ey + eh - t / 2, m = x + w / 2;
    line(l, o, r, o); line(r, o, r, u); line(r, u, l, u); line(l, u, l, o);
    line(l, o, m, ey + eh * 0.6f); line(m, ey + eh * 0.6f, r, o);
    strokePts(fb, p, n, t, c, c, op);
}

// Zeichnet alles ausser dem Hintergrund (Szene/Bild liegt schon im Puffer, DIM: Schwarz).
inline void render(Fb &fb, const State &s) {
    int dx = 0, dy = 0;
    if (s.dim) {   // Versatz wie bisher (alle Ebenen gemeinsam); Masse enthalten den Versatz von 20:48 (+2/-3)
        dx = (s.minute % 5 - 2) * 2; dy = (s.minute % 3 - 1) * 3;
        dimMask(fb, s.motif, s.landscape, s.accent, dx, dy);
        if (s.motif == 5) orbitDim(fb, s.landscape, s.battery, s.accent, dx, dy);   // Orbit-Maske: Fortschritt darueber
        dx -= 2; dy += 3;
    } else if (s.style == Orbit) orbitArc(fb, s.landscape, s.battery, s.accent, s.active, 0, 0);
    char level[12];
    snprintf(level, sizeof level, "%d %%", s.battery < 0 ? 0 : s.battery > 100 ? 100 : s.battery);
    char date[40];
    snprintf(date, sizeof date, "%s%s", s.date, s.h12 ? (s.pm ? " PM" : " AM") : "");
    const El *els = layout(s);
    static const uint8_t ownMotif[5] = {1, 4, 5, 6, 7};
    const DimPos at = dimPos(s.motif), own = dimPos(ownMotif[s.style > Nova ? 0 : s.style]);
    const bool move = s.dim && !s.landscape;
    const int digitsY = move ? at.time - own.time : 0, dateY = move ? at.date - own.date : 0, taskY = move ? at.status - own.status : 0;
    char fitted[64];
    const char *task = s.task ? s.task : "";
    for (const El *e = els; e->kind != K_End; ++e) {
        if (e->kind != K_Text || e->sub != 3) continue;
        const Font &f = UltraFaceData::fonts[e->id];
        if (s.dim) task = fitTask(f, task, fitted, sizeof fitted, e->maxw * 4, e->b, e->c & 4);
        else if (const char *tail = strstr(task, " \267 "))   // aktiv: passt der Wert nicht ins Feld, nur der Name (kein verwaister Punkt)
            if (measure4(f, task, e->b, e->c & 4) > e->maxw * 4) {
                if (strstr(tail, " neu")) task = tail + 3;    // FF17: the number of new hits matters more than the name
                else { snprintf(fitted, sizeof fitted, "%.*s", (int)(tail - task), task); task = fitted; }
            }
    }
    // Startpunkt dynamischer Gruppen (Datum/Akku/Sitzung) fuer gebundene Symbole
    int groupLeft[4] = {0, 0, 0, 0}; bool groupSet[4] = {};
    for (const El *e = els; e->kind != K_End; ++e) {
        if (e->kind != K_Text || e->sub == 2) continue;
        const Font &f = UltraFaceData::fonts[e->id];
        const char *str = e->sub == 0 ? date : e->sub == 1 ? level : task;
        const int tw = (measure4(f, str, e->b, e->c & 4) + 2) / 4;
        const int align = e->c & 3;
        const int gw = e->a + tw;   // Gruppe = Abstand Symbol->Text + Textbreite
        groupLeft[e->sub] = align == 0 ? e->x : align == 2 ? e->x - gw : e->x - gw / 2;
        if (s.landscape && !s.dim && (s.style == Horizont || s.style == Flux)) {
            if (e->sub == 0) groupLeft[0] += 20;
            if (e->sub == 1) groupLeft[1] -= 20;
        }
        if (s.landscape && !s.dim && s.style == Lirifee && e->sub == 0) groupLeft[0] += 12;
        groupSet[e->sub] = true;
    }
    for (const El *e = els; e->kind != K_End; ++e) {
        switch (e->kind) {
            case K_Digits: drawDigits(fb, s, *e, dx, dy + digitsY); break;
            case K_Pill:
                fillRR(fb, e->x + dx, e->y + dy, e->a, e->b, e->c, roleColor(s, *e), e->op);
                // E5e (Codex-Entscheid 2): Ruheuhr ohne Rand · quer 1 px Auswahlfarbe (--h) · hoch 1,5 px Akzent 42 %
                // (= volle Linie 42 % + innere Linie 21 %) · Lirifee hoch vollflaechig im Akzent (role 1) ohne Rand.
                if (s.dim || e->role == 1) break;
                if (s.landscape) ringRR(fb, e->x + dx, e->y + dy, e->a, e->b, e->c, s.active, 255);
                else {
                    ringRR(fb, e->x + dx, e->y + dy, e->a, e->b, e->c, s.accent, 107);
                    ringRR(fb, e->x + dx + 1, e->y + dy + 1, e->a - 2, e->b - 2, e->c - 1, s.accent, 54);
                }
                break;
            case K_Keycap: {
                const float r = e->b / 2.f;
                fillRR(fb, e->x, e->y, e->a, e->b, r, s.pressed ? s.active : e->rgb, s.pressed ? 255 : e->op);
                ringRR(fb, e->x, e->y, e->a, e->b, r, s.accent, s.pressed ? 173 : 71);   // 68 % / 28 %
                break;
            }
            case K_Icon: {
                uint16_t c = roleColor(s, *e);
                const G &g = UltraFaceData::icons[e->id];
                int x = e->x;
                if (e->sub) {   // gebunden an Akku- oder Sitzungsgruppe
                    const int gi = (e->id == 0) ? 1 : 3;
                    if (groupSet[gi]) x = groupLeft[gi] + e->a;
                    if (gi == 1 && s.charge >= 0) c = (uint16_t)s.charge;
                }
                if (s.mail && e->sub && e->id) { envelope(fb, x + dx + g.x, e->y + dy + taskY + g.y, g.w, g.h, c, e->op); break; }
                glyph(fb, g, x + dx, e->y + dy + (e->sub && e->id ? taskY : 0), c, e->op);
                break;
            }
            case K_Text: {
                const Font &f = UltraFaceData::fonts[e->id];
                uint16_t c = roleColor(s, *e);
                const char *str;
                int x;
                if (e->sub == 2) { str = "Men\374"; x = e->x; }
                else {
                    str = e->sub == 0 ? date : e->sub == 1 ? level : task;
                    x = groupLeft[e->sub] + e->a;
                    if (e->sub == 0 && s.date_ink >= 0) c = (uint16_t)s.date_ink;
                    if (e->sub == 1 && s.charge >= 0) c = (uint16_t)s.charge;
                }
                text(fb, f, str, (x + dx) * 4, e->y + dy + (e->sub == 0 ? dateY : e->sub == 3 ? taskY : 0), e->b, e->c & 4, c, e->op, e->maxw * 4);
                break;
            }
        }
    }
}
} // namespace UltraFace
