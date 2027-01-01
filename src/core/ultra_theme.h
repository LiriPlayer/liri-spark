#pragma once
// E4 (Menü+Design-Plan §7.1/7.2) · design record ultra-ui/sparkUI2 and migration.
// Pure C++ (no Arduino): also compiled by the PC tests (vorbereitung/liri-spark/menue-design/e4).
// Never deletes or rewrites sparkUI1 / liri15 keys: the previous app keeps reading them.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "ultra_pics.h"

namespace SparkUI {
// Stable preset numbers: 0 only for migration, new themes are appended.
enum Theme : uint8_t { Classic, Jade, Ion, Iris, Orange, Tanne, Bronze, Mokka, Schiefer, Count };
struct Palette {
    const char *name, *portrait, *landscape;
    uint16_t accent, text, secondary, surface, active, edge, focus;
};
// Accent, secondary, tile and selection from design-karte/entwurf/DESIGN.md (RGB565).
inline constexpr Palette themes[] = {
    {"Klassisch", "", "", 0x7739, 0xffff, 0xb67b, 0x10e5, 0x1145, 0x1145, 0xfcaa},
    {"Jade", "liri_jade_hoch.jpg", "liri_jade_quer.jpg", 0x6777, 0xe7fc, 0x9f1d, 0x0903, 0x11e6, 0x1b6c, 0x6777},
    {"Ion", "liri_ion_hoch.jpg", "liri_ion_quer.jpg", 0x765f, 0xe77f, 0xa57f, 0x10e5, 0x11aa, 0x1b11, 0x765f},
    {"Iris", "liri_iris_hoch.jpg", "liri_iris_quer.jpg", 0xcd1f, 0xf75f, 0xfd7a, 0x20c5, 0x394a, 0x59b1, 0xcd1f},
    {"Orange", "liri_orange_hoch.jpg", "liri_orange_quer.jpg", 0xfd6b, 0xff99, 0xfe92, 0x20e2, 0x4983, 0x7a64, 0xfd6b},
    {"Tanne", "liri_tanne_hoch.jpg", "liri_tanne_quer.jpg", 0x85f2, 0xdf7c, 0xc6d5, 0x0903, 0x1a05, 0x2a87, 0x85f2},
    {"Bronze", "liri_bronze_hoch.jpg", "liri_bronze_quer.jpg", 0xdd4f, 0xf75b, 0xee94, 0x28e2, 0x51a4, 0x6246, 0xdd4f},
    {"Mokka", "liri_mokka_hoch.jpg", "liri_mokka_quer.jpg", 0xc4b0, 0xef1b, 0xde15, 0x20a2, 0x4144, 0x51e6, 0xc4b0},
    {"Schiefer", "liri_schiefer_hoch.jpg", "liri_schiefer_quer.jpg", 0x9db9, 0xe77d, 0xc67b, 0x10e4, 0x29c9, 0x3a4a, 0x9db9},
};
static_assert(sizeof(themes) / sizeof(*themes) == Count);

struct Swatch { const char *name; uint16_t rgb; };
inline constexpr Swatch swatches[16] = {
    {"Schwarz", 0x0000}, {"Graphit", 0x3186}, {"Silber", 0xb67b}, {"Weiss", 0xffff},
    {"Nachtblau", 0x10e5}, {"Blau", 0x229f}, {"Himmel", 0x8ddf}, {"Türkis", 0x07ff},
    {"Petrol", 0x1145}, {"Grün", 0x3668}, {"Mint", 0x7739}, {"Limette", 0xbfe5},
    {"Violett", 0xb49f}, {"Pink", 0xfb78}, {"Rot", 0xf965}, {"Orange", 0xfcaa}};

// 0..15 are explicit swatches. Auto follows the theme for just this field.
constexpr uint8_t Auto = 16;
struct Scheme {
    uint8_t id[5] = {Auto, 0, Auto, Auto, Auto}; // Ziffern, Hintergrund, Datum, Akku, Doppelpunkt
    uint16_t get(int field) const;
};
enum Face : uint8_t { Lirifee, Horizont, Orbit, Flux, Nova, Faces };
enum Dim : uint8_t { DimAuto, DimLirifee, Mondfee, Sternflug, DimHorizont, DimOrbit, DimFlux, DimNova, Schwarz, Dims };

constexpr uint8_t kVersion = 2;
// ultra-ui/sparkUI2. Fixed layout, CRC over everything before crc.
struct Settings {
    uint8_t version = kVersion;
    uint8_t theme = Ion, face = Lirifee, dim = DimAuto;
    Scheme dial;
    uint8_t menuColor = Auto; // Menü-Akzent
    // Empty = built-in/solid, '*' = theme art for the orientation, else a safe SD name.
    char start[41] = {}, back[41] = {};
    uint32_t crc = 0;
};
static_assert(sizeof(Settings) == 96, "Use a new NVS key if the format changes");
static_assert(offsetof(Settings, crc) == 92, "layout");

// The old record ultra-ui/sparkUI1 (read only).
struct SettingsV1 {
    uint8_t theme = Classic, menu = Classic, minutes = 0;
    uint8_t dial[5] = {3, 0, 10, 2, 15};
    char start[41] = {}, face[41] = {};
};
static_assert(sizeof(SettingsV1) == 90, "layout");

inline uint32_t crc32(const uint8_t *d, size_t n) {
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *d++;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}
inline uint32_t checksum(const Settings &s) { return crc32(reinterpret_cast<const uint8_t *>(&s), offsetof(Settings, crc)); }
inline void seal(Settings &s) { s.crc = checksum(s); }

inline bool nameOk(const char *n, bool themeArt) {
    if (n[40]) return false;
    if (!*n) return true;
    if (!strcmp(n, "*")) return themeArt;
    return UltraPics::safeName(n);
}
inline bool valid(const Settings &s) {
    if (s.version != kVersion || !s.theme || s.theme >= Count || s.face >= Faces || s.dim >= Dims) return false;
    for (auto i : s.dial.id) if (i > Auto) return false;
    if (s.menuColor > Auto) return false;
    return nameOk(s.start, true) && nameOk(s.back, true) && s.crc == checksum(s);
}
inline bool validV1(const SettingsV1 &s) {
    if (s.theme >= 5 || s.menu >= 5 || s.minutes > 1) return false;
    for (auto i : s.dial) if (i > Auto || (i == Auto && !s.theme)) return false;
    return nameOk(s.start, s.theme) && nameOk(s.face, s.theme);
}
inline int channel(uint16_t v, int k) {
    return k == 0 ? (v >> 11) * 255 / 31 : k == 1 ? ((v >> 5) & 63) * 255 / 63 : (v & 31) * 255 / 31;
}
inline uint8_t nearestSwatch(uint16_t c) {
    uint8_t best = 0;
    long bestD = -1;
    for (uint8_t i = 0; i < 16; ++i) {
        long d = 0;
        for (int k = 0; k < 3; ++k) { const long x = channel(c, k) - channel(swatches[i].rgb, k); d += x * x; }
        if (bestD < 0 || d < bestD) { bestD = d; best = i; }
    }
    return best;
}
// Theme with its own pictures and colours. Style and manual DIM motif stay (§7.4).
inline Settings preset(uint8_t id, uint8_t face = Lirifee, uint8_t dim = DimAuto) {
    Settings s;
    s.theme = id && id < Count ? id : Ion;
    s.face = face < Faces ? face : Lirifee;
    s.dim = dim < Dims ? dim : DimAuto;
    s.start[0] = s.back[0] = '*';
    seal(s);
    return s;
}
// §7.2: theme 1-4 stay, Klassisch -> Ion with its explicit colours, own menu colour -> nearest
// swatch, Minutenleiste -> Lirifee without rail, DIM Auto, picture names and '*' kept.
// The old Classic palette ids are explicit swatches, so its look is kept as overrides.
inline Settings migrate(const SettingsV1 &v) {
    Settings s;
    s.theme = v.theme ? v.theme : Ion;
    for (int i = 0; i < 5; ++i) s.dial.id[i] = v.dial[i];
    s.menuColor = v.menu == s.theme ? Auto : nearestSwatch(themes[v.menu].accent);
    strncpy(s.start, v.start, 40);
    strncpy(s.back, v.face, 40);
    s.face = Lirifee;
    s.dim = DimAuto;
    seal(s);
    return s;
}
// Menu palette = theme palette, optionally with its own accent.
inline Palette menuPalette(const Settings &s) {
    Palette p = themes[s.theme && s.theme < Count ? s.theme : Ion];
    if (s.menuColor < Auto) p.accent = p.focus = swatches[s.menuColor].rgb;
    return p;
}
// What a theme change resets (shown as «wird zurückgesetzt» before it happens).
inline bool ownColours(const Settings &s) {
    const Scheme d;
    return memcmp(s.dial.id, d.id, sizeof d.id) || s.menuColor != Auto;
}
inline bool ownPicture(const char *n) { return *n && strcmp(n, "*"); }

const Settings &current();
bool save(const Settings &s);
bool apply(uint8_t id);
const Palette &menu();
inline const Palette &dial() { return themes[current().theme && current().theme < Count ? current().theme : Ion]; }
bool ramOnly();
} // namespace SparkUI
