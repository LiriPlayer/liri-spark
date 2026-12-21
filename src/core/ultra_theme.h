#pragma once
#include <stdint.h>

// Stable preset numbers are part of the ultra-ui/sparkUI1 record.
namespace SparkUI {
enum Theme : uint8_t { Classic, Jade, Ion, Iris, Orange, Count };
struct Palette {
    const char *name, *portrait, *landscape;
    uint16_t accent, text, secondary, surface, active, edge, focus;
};
inline constexpr Palette themes[] = {
    {"Klassisch", "", "", 0x7739, 0xffff, 0xb67b, 0x10e5, 0x1145, 0x1145, 0xfcaa},
    {"Jade", "liri_jade_hoch.jpg", "liri_jade_quer.jpg",
     0x7fb5, 0xe7fc, 0xaffe, 0x08e3, 0x09e6, 0x1b6c, 0x7fb5},
    {"Ion", "liri_ion_hoch.jpg", "liri_ion_quer.jpg",
     0x66df, 0xe77f, 0x9e5f, 0x08c5, 0x116a, 0x1b11, 0x66df},
    {"Iris", "liri_iris_hoch.jpg", "liri_iris_quer.jpg",
     0xd51f, 0xf75f, 0xe63f, 0x1885, 0x310a, 0x59b1, 0xd51f},
    {"Orange", "liri_orange_hoch.jpg", "liri_orange_quer.jpg",
     0xfd48, 0xff99, 0xfeb0, 0x20a1, 0x4182, 0x7a64, 0xfd48}
};
static_assert(sizeof(themes)/sizeof(*themes)==Count);

// 0..15 are explicit swatches. Auto follows the preset for just this field.
constexpr uint8_t Auto = 16;
struct Scheme {
    uint8_t id[5] = {3, 0, 10, 2, 15};
    uint16_t get(int field) const;
};
struct Settings {
    uint8_t theme = Classic, menu = Classic, minutes = 0;
    Scheme dial;
    // Empty = built-in/solid, '*' = orientation-specific art, else a safe SD name.
    char start[41] = {}, face[41] = {};
};
static_assert(sizeof(Settings)==90, "Use a new NVS key if the format changes");
inline Scheme defaults(uint8_t id) {
    return id ? Scheme{{Auto,0,Auto,Auto,Auto}} : Scheme{};
}
inline Settings preset(uint8_t id) {
    Settings s;
    s.theme = s.menu = id;
    s.dial = defaults(id);
    if (id) s.start[0] = s.face[0] = '*';
    return s;
}
const Settings &current();
bool save(const Settings &s);
bool apply(uint8_t id);
inline const Palette &menu() { return themes[current().menu]; }
inline const Palette &dial() { return themes[current().theme]; }
} // namespace SparkUI
