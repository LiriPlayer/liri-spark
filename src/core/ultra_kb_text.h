// 27.12.2026 M7 · The on-screen keyboard edits one byte per character (Latin-1). Callers use UTF-8:
// convert when it opens and when it closes, and pick the CP437 glyph when drawing with the pixel font.
// Pure C++ (works with String and std::string, PC test in M27-module/kb_test.cpp).
#pragma once
#include <stdint.h>
namespace UltraKb {
// false = text has characters outside Latin-1 (or is no valid UTF-8): leave it untouched
template <class S> bool toLatin(const S &in, S &out) {
    out = S();
    const int n = (int)in.length();
    for (int i = 0; i < n; ++i) {
        const uint8_t c = (uint8_t)in[i];
        if (c < 0x80) { out += (char)c; continue; }
        if ((c != 0xc2 && c != 0xc3) || i + 1 >= n || ((uint8_t)in[i + 1] & 0xc0) != 0x80) return false;
        const uint8_t d = (uint8_t)in[++i];
        out += (char)(c == 0xc3 ? d + 0x40 : d);
    }
    return true;
}
template <class S> S toUtf8(const S &in) {
    S out = S();
    for (int i = 0; i < (int)in.length(); ++i) {
        const uint8_t c = (uint8_t)in[i];
        if (c < 0x80) out += (char)c;
        else { out += (char)(0xc0 | (c >> 6)); out += (char)(0x80 | (c & 0x3f)); }
    }
    return out;
}
// bytes the caller gets; limits (SSID 32, password 63 ...) count these
template <class S> int bytes(const S &in) {
    int n = 0;
    for (int i = 0; i < (int)in.length(); ++i) n += (uint8_t)in[i] < 0x80 ? 1 : 2;
    return n;
}
inline char glyph(char k) {
    switch ((uint8_t)k) {
        case 0xe4: return (char)0x84; case 0xf6: return (char)0x94; case 0xfc: return (char)0x81;
        case 0xc4: return (char)0x8e; case 0xd6: return (char)0x99; case 0xdc: return (char)0x9a;
        case 0xdf: return (char)0xe1; case 0xa7: return (char)0x15; case 0xe9: return (char)0x82;
        case 0xe8: return (char)0x8a; case 0xe0: return (char)0x85; case 0xe7: return (char)0x87;
        case 0xf9: return (char)0x97; case 0xa3: return (char)0x9c; case 0xb5: return (char)0xe6;
        case 0xb0: return (char)0xf8; case 0xa8: return '"';
    }
    return (uint8_t)k < 0x80 ? k : '?';
}
template <class S> S shown(const S &in) {
    S out = S();
    for (int i = 0; i < (int)in.length(); ++i) out += glyph(in[i]);
    return out;
}
} // namespace UltraKb
