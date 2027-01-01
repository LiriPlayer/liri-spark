#pragma once
// Menues nach Codex-Schriftprobe (Masse-menus.json): Inter-Texte, Strichsymbole, Kopf, Fussaktion,
// Seitenanzeige. Zeichnet auf einfarbigem Grund (Schwarz oder Kachelflaeche): Kantenglaettung gegen
// die bekannte Grundfarbe, Ausgabe ueber eine Punktfunktion (Uhr: Canvas, PC: Puffer).
#include "ultra_face.h"
#include "ultra_theme.h"
#include "ultra_ui.h"

namespace UltraMenu {
using namespace UltraFaceTypes;
using UltraFace::mix;

typedef void (*Plot)(int x, int y, uint16_t c);
inline Plot &plot() { static Plot p = nullptr; return p; }

inline uint16_t over(uint16_t ink, uint16_t bg, int a) {   // a 0..255
    if (a >= 255) return ink;
    return mix(bg, ink, a / 255.f);
}
// UTF-8 (Menues) und Latin-1 (Zifferblatt) gemeinsam: 2-Byte-Folge -> Codepunkt, sonst Byte.
inline uint16_t nextCp(const uint8_t *&p) {
    const uint8_t c = *p++;
    if (c >= 0xc2 && c <= 0xdf && (*p & 0xc0) == 0x80) return (uint16_t)(((c & 0x1f) << 6) | (*p++ & 0x3f));
    if (c >= 0xe0 && c <= 0xef && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80) {
        const uint16_t u = (uint16_t)(((c & 0x0f) << 12) | ((p[0] & 0x3f) << 6) | (p[1] & 0x3f));
        p += 2;
        return u == 0x2026 ? '.' : u;   // Auslassungszeichen -> Punkt (kein eigenes Zeichen)
    }
    return c;
}
inline const G *glyphOf(const Font &f, uint16_t cp) {
    const G *g = UltraFace::find(f, cp);
    return g ? g : UltraFace::find(f, '?');
}
inline int width4(const Font &f, const char *s, int track4 = 0, int n = -1) {
    int w = 0; uint16_t prev = 0;
    const uint8_t *p = (const uint8_t *)s, *end = n < 0 ? nullptr : p + n;
    while (*p && (!end || p < end)) {
        const uint16_t cp = nextCp(p);
        if (prev) w += UltraFace::kern(f, prev, cp);
        w += glyphOf(f, cp)->adv4 + track4; prev = cp;
    }
    return w;
}
inline int width(const Font &f, const char *s, int track4 = 0) { return (width4(f, s, track4) + 2) / 4; }
inline void glyphSolid(const G &g, int ox, int oy, uint16_t ink, uint16_t bg) {
    const uint8_t *p = UltraType::runs(g);
    const int n = g.w * g.h;
    int i = 0;
    Plot put = plot();
    if (!put) return;
    uint16_t shade[16];
    for (int a = 0; a < 16; ++a) shade[a] = over(ink, bg, a * 17);
    while (i < n) {
        const uint8_t b = *p++;
        const int a = b >> 4, len = (b & 15) + 1;
        if (a) for (int k = 0; k < len; ++k) put(ox + g.x + (i + k) % g.w, oy + g.y + (i + k) / g.w, shade[a]);
        i += len;
    }
}
// Linksbuendig ab x (Pixel), Grundlinie base. maxw > 0: kuerzt mit ".." (wie bisher).
inline void text(const Font &f, const char *s, int x, int base, int track4, uint16_t ink, uint16_t bg, int maxw = 0) {
    if (maxw > 0 && width(f, s, track4) > maxw) {
        const int dots = width(f, "..", track4);
        char buf[96]; int keep = 0;
        const uint8_t *p = (const uint8_t *)s;
        while (*p) {
            const uint8_t *q = p; nextCp(q);
            if (width4(f, s, track4, (int)(q - (const uint8_t *)s)) / 4 + dots > maxw || (q - (const uint8_t *)s) > 90) break;
            p = q; keep = (int)(p - (const uint8_t *)s);
        }
        memcpy(buf, s, keep); buf[keep] = '.'; buf[keep + 1] = '.'; buf[keep + 2] = 0;
        text(f, buf, x, base, track4, ink, bg, 0);
        return;
    }
    int x4 = x * 4; uint16_t prev = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p;) {
        const uint16_t cp = nextCp(p);
        const G *g = glyphOf(f, cp);
        if (prev) x4 += UltraFace::kern(f, prev, cp);
        if (g->w) glyphSolid(*g, (x4 + 2) >> 2, base, ink, bg);
        x4 += g->adv4 + track4; prev = cp;
    }
}
inline void textCentre(const Font &f, const char *s, int cx, int base, int track4, uint16_t ink, uint16_t bg, int maxw = 0) {
    int w = width(f, s, track4);
    if (maxw > 0 && w > maxw) w = maxw;
    text(f, s, cx - w / 2, base, track4, ink, bg, maxw);
}
// Grundlinie fuer vertikal zentrierten Text (Inter: Zeilenmitte + 0,3633 em, wie Browser-Layout)
inline int baseFor(const Font &f, int cy) { return cy + (int)lroundf(0.3633f * f.size); }

inline int iconIndex(const char *name, int size) {
    for (int i = 0; i < UltraFaceData::iconCount; ++i)
        if (UltraFaceData::iconSize[i] == size && !strcmp(UltraFaceData::iconName[i], name)) return i;
    return -1;
}
inline bool icon(const char *name, int size, int x, int y, uint16_t ink, uint16_t bg) {
    const int i = iconIndex(name, size);
    if (i < 0) return false;
    glyphSolid(UltraFaceData::icons[i], x, y, ink, bg);
    return true;
}
// Abgerundetes Rechteck mit Kantenglaettung gegen bg
inline void rr(float x, float y, float w, float h, float r, uint16_t fill, uint16_t bg) {
    Plot put = plot();
    if (!put) return;
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); ++py)
        for (int px = (int)floorf(x); px < (int)ceilf(x + w); ++px) {
            const float a = UltraFace::rrCover(px, py, x, y, w, h, r);
            if (a > 0) put(px, py, a >= 1 ? fill : over(fill, bg, (int)lroundf(a * 255)));
        }
}

// E5e: Kreis/Rechteck mit feiner heller Innenkante (1 px Weiss mit edgeOp), Kantenglaettung gegen bg.
inline void rrEdge(float x, float y, float w, float h, float r, uint16_t fill, int edgeOp, uint16_t bg) {
    Plot put = plot();
    if (!put) return;
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); ++py)
        for (int px = (int)floorf(x); px < (int)ceilf(x + w); ++px) {
            const float a = UltraFace::rrCover(px, py, x, y, w, h, r);
            if (a <= 0) continue;
            const float in = UltraFace::rrCover(px, py, x + 1, y + 1, w - 2, h - 2, r - 1);
            const uint16_t c = over(0xffff, fill, (int)lroundf((a - in) / a * edgeOp));
            put(px, py, a >= 1 ? c : over(c, bg, (int)lroundf(a * 255)));
        }
}
// E5e (Codex-Entscheid 3): Themenpunkt hoch und quer gleich. Tanne/Bronze/Mokka/Schiefer dunkler als der Akzent
// (Hochvorlage) mit heller Innenkante (Weiss 22 %), die uebrigen im Akzent. Beschriftung bleibt im Akzent.
inline void themeDot(int themeIndex, float x, float y, float d, uint16_t accent, uint16_t bg) {
    uint16_t c = 0;
    switch (themeIndex) {
        case 5: c = 0x3369; break;   // Tanne    #346D4A
        case 6: c = 0xb3e9; break;   // Bronze   #B37C48
        case 7: c = 0x7247; break;   // Mokka    #74483B
        case 8: c = 0x63b1; break;   // Schiefer #60778F
        default: rr(x, y, d, d, d / 2, accent, bg); return;
    }
    rrEdge(x, y, d, d, d / 2, c, 56, bg);
}

// --- Kennungen Menue -> Symbol (Vorlage), unbekannt -> nur Text ---
struct IconFor { const char *label, *icon; };
inline const char *iconFor(const char *label) {
    static const IconFor t[] = {
        {"Sub-GHz", "sub"}, {"Dateien", "folder"}, {"WLAN", "wifi"}, {"NFC", "nfc"}, {"RFID", "nfc"}, {"GPS", "gps"},
        {"System", "system"}, {"Bluetooth", "bt"}, {"BLE", "bt"}, {"LoRa", "lora"}, {"Skripte", "script"},
        {"Transfer", "transfer"}, {"Kabel", "cable"}, {"Werkzeuge", "tools"}, {"Design", "design"},
        {"Uhr & Zeit", "time"}, {"Bedienung", "system"}, {"Ton & Haptik", "sound"}, {"Akku & Energie", "battery"},
        {"Gerät", "tools"}, {"Mikrofon", "mic"}, {"IR", "sub"}, {"Infrarot", "sub"}, {"Uhr", "time"},
        {"Medien", "images"},
    };
    for (auto &e : t) if (!strcmp(label, e.label)) return e.icon;
    return nullptr;
}
// Elternname fuer den zweizeiligen Kopf (Vorlage); unbekannt -> nur Titel.
inline const char *parentOf(const char *title) {
    static const IconFor t[] = {
        {"Schrift","Design"}, {"Menüschrift","Schrift"}, {"Ziffernschrift","Schrift"},
        {"Dateiaktionen","Dateien"}, {"WLAN-Netze","WLAN"}, {"BLE-Geräte","Bluetooth"}, {"System", "Einstellungen"}, {"Design", "System"}, {"Themen", "Design"}, {"Zifferblatt", "Design"},
        {"Ruheuhr", "Design"}, {"Bilder", "Design"}, {"Farben", "Design"}, {"Uhr & Zeit", "System"},
        {"Bedienung", "System"}, {"Ton & Haptik", "System"}, {"Akku & Energie", "System"}, {"Gerät", "System"},
        {"Weitere", "System"}, {"Schnellzugriff", "Einstellungen"}, {"Startbild", "Bilder"}, {"Hintergrund", "Bilder"},
        {"Meine Medien", "Medien"}, {"Liri Medien", "Medien"}, {"Meine Bilder", "Meine Medien"},
        {"Meine Videos", "Meine Medien"}, {"Zifferblätter", "Liri Medien"}, {"Startbildschirme", "Liri Medien"},
    };
    for (auto &e : t) if (!strcmp(title, e.label)) return e.icon;
    return nullptr;
}

struct Theme { uint16_t accent, secondary, surface, active; };
// Farben aus der Vorlage (fest): Titel F6F8FC, Status D5DBE5, Fusstext hoch BAC3CE / quer C3CBD6, Punkt 626976
constexpr uint16_t kTitle = 0xf7df, kStat = 0xd6dc, kFootH = 0xbe19, kFootQ = 0xc65a, kDot = 0x634e;

// Kopf. hoch: Elternname klein (Zweitfarbe) ueber Titel, rechts Seitenanzeige oder Uhrzeit + Akku.
// quer: Titel links, Elternname rechts im Akzent. Grund Schwarz.
inline void header(bool landscape, const char *title, const char *parent, int pages, int page,
                   const char *clock, const Theme &t, int W) {
    using namespace UltraFaceData;
    if (!landscape) {
        const Font &ft = UltraType::font(MF_TITLE_H), &fp = UltraType::font(MF_PARENT_H);
        // S14 (Codex-Abnahme S13b): einzeilige Köpfe aus der runden Ecke (x 56, Uhr 282, Akku 335).
        // S15 (Codex-Abnahme S14): zweizeilig beide Zeilen ab x 64, Mitte y 30 und 56, rechte Grenze 270.
        const int right = pages > 1 ? 300 : 290, statX = 282;
        if (parent) {
            text(fp, parent, 64, baseFor(fp, 30), 1, t.secondary, 0, 270 - 64);
            text(ft, title, 64, baseFor(ft, 56), -4, kTitle, 0, 270 - 64);
        } else {
            const int dots = UltraUI::pagerX(W, false, pages) - 12;
            const int end = pages > 1 ? (dots < right ? dots : right) : (clock ? 270 : right);
            text(ft, title, 56, baseFor(ft, 44), -4, kTitle, 0, end - 56);
        }
        if (pages > 1) {
            // Seitenanzeige zeichnet ultraPaintNav über pager()
        } else if (clock) {
            const Font &fs = UltraType::font(MF_STAT);
            text(fs, clock, statX, 34 + baseFor(fs, 10), -2, kStat, 0);
            icon("battery", 24, statX + 53, 33, t.accent, 0);
        }
    } else {
        const Font &ft = UltraType::font(MF_TITLE_Q), &fp = UltraType::font(MF_PARENT_Q);
        // S14/S15: Titel ab x 64, Zeilenmitte y 42, rechts bis W - 64 bzw. ab zwei Seiten 12 px vor dem
        // Löschfeld der Punkte. Kein Platz: Elternname weg, Titel bleibt ganz.
        const int left = 64, right = pages > 1 ? UltraUI::pagerClearX(W, true, pages) - 12 : W - 64;
        int titleRoom = right - left;
        if (parent) {
            const int pw = width(fp, parent);
            if (width(ft, title) + 20 + pw <= titleRoom) {
                text(fp, parent, right - pw, baseFor(fp, 42), 0, t.accent, 0);
                titleRoom -= pw + 20;
            }
        }
        text(ft, title, left, baseFor(ft, 42), 0, kTitle, 0, titleRoom);
    }
}
// S15: Seitenanzeige oben rechts (nur ab zwei Seiten). quer: gefüllt/Ring im Akzent, hoch: Strich + Punkte.
inline void pager(bool landscape, int pages, int page, const Theme &t, int W) {
    if (pages < 2) return;
    const int n = UltraUI::dotsShown(pages), on = page < n - 1 ? page : n - 1, y = UltraUI::pagerY(landscape);
    int x = UltraUI::pagerX(W, landscape, pages);
    for (int i = 0; i < n; ++i) {
        if (landscape) {
            rr(x - 5, y - 5, 10, 10, 5, t.accent, 0);
            if (i != on) rr(x - 3.5f, y - 3.5f, 7, 7, 3.5f, 0, t.accent);
            x += UltraUI::dotsPitch;
        } else {
            const int w = i == on ? UltraUI::pagerBar : UltraUI::pagerDot;
            rr(x, y - 4, w, 9, 4.5f, i == on ? t.accent : kDot, 0);
            x += w + UltraUI::pagerGap;
        }
    }
}
// Fussaktion frei auf Schwarz: Symbol + «Zurück» bzw. «Uhr» (cy = Mitte der Zeile)
inline void footer(bool landscape, bool clock, int cx, int cy, const Theme &t) {
    using namespace UltraFaceData;
    const Font &f = UltraType::font(landscape ? MF_FOOT_Q : MF_FOOT_H);
    const char *label = clock ? "Uhr" : "Zur\303\274ck";
    const int is = landscape ? 25 : 24, gap = landscape ? 10 : 9;
    const int tw = width(f, label, landscape ? 0 : -2);
    const int x0 = cx - (is + gap + tw) / 2;
    icon(clock ? "time" : "back", is, x0, cy - is / 2, t.accent, 0);
    text(f, label, x0 + is + gap, baseFor(f, cy), landscape ? 0 : -2, landscape ? kFootQ : kFootH, 0);
}
// Kachel: Flaeche ohne Umriss (Auswahl = Auswahlfarbe), Symbol 36/34 px ueber dem Text, sonst Text mittig.
inline void card(bool landscape, int x, int y, int w, int h, const char *label, const char *iconName, bool focus,
                 bool secondaryIcon, const Theme &t, uint16_t ink, int lines = 1) {
    using namespace UltraFaceData;
    const uint16_t fill = focus ? t.active : t.surface;
    rr(x, y, w, h, landscape ? 21 : 24, fill, 0);
    const Font &f = UltraType::font(landscape ? MF_TILE_Q : MF_TILE_H);
    const int track = landscape ? 0 : -2;
    if (iconName) {
        const int is = landscape ? 34 : 36;
        const int iy = y + (landscape ? 32 : 20);
        icon(iconName, is, x + (w - is) / 2, iy, secondaryIcon ? t.secondary : t.accent, fill);
        // E5e: quer nur 3 px Seitenrand (Vorlage «Akku & Energie» 140 px in 147 px Kachel)
        textCentre(f, label, x + w / 2, baseFor(f, iy + is + (landscape ? 17 : 19)), track, ink, fill, landscape ? w - 6 : w - 16);
    } else {
        (void)lines;
        textCentre(f, label, x + w / 2, baseFor(f, y + h / 2), track, ink, fill, w - 16);
    }
}
// E5: Zeile/Kachel der Sonderraster zeichnen. Rueckgabe false = normale Kachel.
inline bool drawSpecial(int kind, const char *rawLabel, bool selected, bool focus, int slot, int bx, int by, int bw, int bh,
                        bool q, const Theme &t, const char *themeName, int face, uint16_t black = 0) {
    struct { int x, y, w, h; } b{bx, by, bw, bh};
    struct { bool selected; } o{selected};
    using namespace UltraFaceData;
    char lab[64], val[48] = "";
    snprintf(lab, sizeof lab, "%s", rawLabel);
    if (char *c = strstr(lab, ": ")) { snprintf(val, sizeof val, "%s", c + 2); *c = 0; }
    if (!strcmp(lab, "Ruheuhr-Motiv")) strcpy(lab, "Ruheuhr");
    auto is = [&](const char *s) { return !strcmp(lab, s); };
    if (kind == 1 && q) {   // quer: Kachel 3 x 2 mit Symbol 34, Name 20/550, Wert 16/550 (Vorlage looks/display quer)
        const bool alt = focus || o.selected;
        const uint16_t fill = alt ? t.active : t.surface;
        rr(b.x, b.y, b.w, b.h, 21, fill, black);
        const char *ic = is("Themen") ? "design" : is("Ruheuhr") ? "moon" : is("Bilder") ? "folder" :
                         is("Farben") || is("Schrift") ? "system" : "time";
        if (is("Themen")) snprintf(val, sizeof val, "%s", themeName);
        const bool withValue = *val != 0;
        icon(ic, 34, b.x + (b.w - 34) / 2, b.y + (withValue ? 20 : 32), alt ? t.accent : t.accent, fill);
        const auto &f = UltraType::font(MF_TILE_Q);
        textCentre(f, lab, b.x + b.w / 2, baseFor(f, b.y + (withValue ? 70 : 83)), 0, alt ? t.accent : 0xf7df, fill, b.w - 12);
        if (withValue) { const auto &fv = UltraType::font(MF_SMALL_Q); textCentre(fv, val, b.x + b.w / 2, baseFor(fv, b.y + 97), 0, t.secondary, fill, b.w - 12); }
        if (o.selected) icon("check", 21, b.x + b.w - 30, b.y + 8, t.accent, fill);
        return true;
    }
    if (kind == 1) {
        const bool alt = focus || o.selected;
        const uint16_t fill = alt ? t.active : t.surface;
        rr(b.x, b.y, b.w, b.h, 19, fill, black);
        const char *ic = is("Themen") ? "design" : is("Ruheuhr") ? "moon" : is("Bilder") ? "folder" :
                         is("Farben") || is("Schrift") ? "system" : "time";
        icon(ic, 28, b.x + 16, b.y + 17, alt ? t.accent : t.secondary, fill);
        const auto &f = UltraType::font(MF_TILE_H);
        text(f, lab, b.x + 58, baseFor(f, b.y + 31), -2, 0xf7df, fill, 190);
        if (is("Themen")) snprintf(val, sizeof val, "%s", themeName);
        if (o.selected && !*val) icon("check", 21, b.x + 325, b.y + 20, t.accent, fill);
        else if (*val) {
            const auto &fv = UltraType::font(MF_VALUE);
            const int w = width(fv, val, -2);
            text(fv, val, b.x + b.w - 16 - (w < 130 ? w : 130), baseFor(fv, b.y + 30), -2, t.accent, fill, 130);
        } else icon("next", 21, b.x + 325, b.y + 20, t.accent, fill);
        return true;
    }
    if (kind == 2 && slot < SparkUI::Count - 1) {
        const auto &pt = SparkUI::themes[slot + 1];
        const bool chosen = o.selected;
        const uint16_t fill = chosen || focus ? pt.active : pt.surface;
        rr(b.x, b.y, b.w, b.h, q ? 21 : 19, fill, black);
        if (!q) {
            themeDot(slot + 1, b.x + 12, b.y + 30.5f, 18, pt.accent, fill);
            const auto &f = UltraType::font(MF_THEME);
            text(f, lab, b.x + 39, baseFor(f, b.y + 39), -2, pt.accent, fill, b.w - 70);
            if (chosen) icon("check", 21, b.x + 144, b.y + 29, pt.accent, fill);
        } else {
            themeDot(slot + 1, b.x + b.w / 2 - 11, b.y + 39, 22, pt.accent, fill);
            const auto &f = UltraType::font(MF_THEME_Q);
            textCentre(f, lab, b.x + b.w / 2, baseFor(f, b.y + 78), 0, pt.accent, fill, b.w - 10);
            if (chosen) icon("check", 21, b.x + b.w - 30, b.y + 8, pt.accent, fill);
        }
        return true;
    }
    if (kind == 3) {
        // Anzeige-Reihenfolge der Vorlage: Automatisch, Lirifee, Schwarz, Mondfee, Sternflug, Horizont, Orbit, Flux, Nova
        static const char *const icons[] = {"time", "fairy", "dim-black", "moon", "dim-spark", "dim-horizon", "dim-orbit", "dim-flux", "dim-nova"};
        const bool chosen = o.selected;
        const uint16_t fill = chosen || focus ? t.active : t.surface;
        rr(b.x, b.y, b.w, b.h, 18, fill, black);
        const char *ic = slot < 9 ? icons[slot] : "moon";
        const auto &f = UltraType::font(MF_TILE_Q);   // 20/550
        if (q) {   // quer 3 x 3: Symbol oben, Name mittig, bei Automatisch Wert darunter
            static const char *const faces[] = {"Lirifee", "Horizont", "Orbit", "Flux", "Nova"};
            // S16 (Codex-Abnahme S8): Inter 18/550, Symbole und Häkchen 26
            const auto &fq = UltraType::font(MF_DIM_Q);
            icon(ic, 26, b.x + (b.w - 26) / 2, b.y + (slot ? 16 : 5), t.accent, fill);
            textCentre(fq, lab, b.x + b.w / 2, baseFor(fq, b.y + (slot ? 56 : 45)), 0, chosen ? t.accent : 0xf7df, fill, b.w - 12);
            if (!slot) { const auto &fv = UltraType::font(MF_SMALL_Q); textCentre(fv, faces[face < 5 ? face : 0], b.x + b.w / 2, baseFor(fv, b.y + 67), 0, t.secondary, fill, b.w - 12); }
            if (chosen) icon("check", 26, b.x + b.w - 37, b.y + 8, t.accent, fill);
            return true;
        }
        icon(ic, 23, b.x + 12, b.y + b.h / 2 - 12, t.accent, fill);
        text(f, lab, b.x + 44, baseFor(f, b.y + b.h / 2), -2, chosen ? t.accent : 0xf7df, fill, b.w - 70);
        if (slot == 0 && !q) {
            static const char *const faces[] = {"Lirifee", "Horizont", "Orbit", "Flux", "Nova"};
            const auto &fs = UltraType::font(MF_PARENT_Q);
            const char *v = faces[face < 5 ? face : 0];
            text(fs, v, b.x + 318 - width(fs, v, -2), baseFor(fs, b.y + 31), -2, t.secondary, fill);
        }
        if (chosen) icon("check", 21, b.x + b.w - 30, b.y + b.h / 2 - 10, t.accent, fill);
        return true;
    }
    if (kind == 4) {   // Schnellzugriff: Symbol, Name (+ Wert), Schalter bei Ein/Aus; Ein = Auswahlfarbe (Vorlage quick)
        const bool hasSwitch = !strcmp(val, "Ein") || !strcmp(val, "Aus") || !strcmp(val, "Fehler");
        const bool on = !strcmp(val, "Ein");
        const char *ic = is("Helligkeit") ? "sun" : is("Vibration") ? "vibrate" : is("Ruheuhr") ? "moon" :
                         is("Armheben") ? "lift" : is("Auszeit") ? "time" : "cable";
        const char *name = is("Helligkeit") ? "Licht" : is("USB-Laufwerk") ? "USB" : lab;
        const uint16_t fill = (on && !q) || focus ? t.active : t.surface;
        rr(b.x, b.y, b.w, b.h, q ? 21 : 24, fill, black);
        if (!q) {
            const int iy = b.y + 20;
            icon(ic, 36, b.x + (b.w - 36) / 2, iy, (slot % 2) ? t.secondary : t.accent, fill);
            char line[64];
            if (!hasSwitch && *val) snprintf(line, sizeof line, "%s %s", name, val); else snprintf(line, sizeof line, "%s", name);
            const auto &f = UltraType::font(MF_TILE_H);
            textCentre(f, line, b.x + b.w / 2, baseFor(f, iy + 36 + 19), -2, !strcmp(val, "Fehler") ? 0xfcaa : 0xf7df, fill, b.w - 16);
            if (hasSwitch) {   // E5e: Schieber 12 px, Aus links weiss, Ein rechts dunkel (Vorlage quick hoch)
                const float sx = b.x + b.w - 45.5f, sy = b.y + 14;
                const uint16_t track = on ? t.accent : 0x630d;
                rr(sx, sy, 31, 18, 9, track, fill);
                rr(on ? sx + 16 : sx + 3, sy + 3, 12, 12, 6, on ? 0x0041 : 0xffff, track);
            }
        } else {
            const bool sub = *val != 0;
            icon(ic, 34, b.x + (b.w - 34) / 2, b.y + (sub ? 20 : 32), t.accent, fill);
            const auto &f = UltraType::font(MF_TILE_Q);
            textCentre(f, name, b.x + b.w / 2, baseFor(f, b.y + (sub ? 72 : 83)), 0, 0xf7df, fill, b.w - 12);
            if (hasSwitch) {   // E5e: Schieber 11 px, Abstand 2 (Vorlage quick quer)
                const float sx = b.x + b.w / 2 - 16, sy = b.y + 90.5f;
                const uint16_t track = on ? t.accent : 0x428c;   // S16: Aus-Spur #425060
                rr(sx, sy, 32, 15, 7.5f, track, fill);
                rr(on ? sx + 19 : sx + 2, sy + 2, 11, 11, 5.5f, on ? 0x0883 : 0xffff, track);
            }
            else if (sub) { const auto &fv = UltraType::font(MF_SMALL_Q); textCentre(fv, val, b.x + b.w / 2, baseFor(fv, b.y + 97), 0, t.secondary, fill, b.w - 12); }
        }
        return true;
    }
    return false;
}
} // namespace UltraMenu
