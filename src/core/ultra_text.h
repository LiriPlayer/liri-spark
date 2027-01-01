#pragma once
// 24.12.2026 (S13, Codex-Vorgabe S12 §6): Text für Inter vorbereiten – UTF-8 zeichenweise lesen,
// umbrechen, Dateinamen in der Mitte kürzen. Reines C++ (auch PC-Test s12/test_text.cpp).
// Ausfall: kaputte Bytefolge oder Zeichen ohne Glyphe -> genau ein «?»; alte Windows-Dateien (Latin-1)
// zeigen ihre Umlaute trotzdem richtig.
#include "ultra_menu_ui.h"
#include <string.h>
#include <string>
#include <vector>

namespace UltraText {
using UltraFaceTypes::Font;

// One code point; returns its length in bytes. Invalid byte = 1 byte, taken as Latin-1.
inline int decode(const uint8_t *p, size_t n, uint32_t &cp) {
    const uint8_t c = p[0];
    cp = c;
    if (c < 0x80) return 1;
    const int len = c >= 0xc2 && c <= 0xdf ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 1;
    if (len == 1 || (size_t)len > n) return 1;
    uint32_t v = c & (0xff >> (len + 1));
    for (int i = 1; i < len; ++i) {
        if ((p[i] & 0xc0) != 0x80) return 1;
        v = v << 6 | (p[i] & 0x3f);
    }
    if ((len == 3 && v < 0x800) || (len == 4 && (v < 0x10000 || v > 0x10ffff)) || (v >= 0xd800 && v < 0xe000)) return 1;
    cp = v;
    return len;
}
// what is drawn for this code point: itself or the replacement
inline uint16_t shown(const Font &f, uint32_t cp) {
    if ((cp == 0xb5 || cp == 0x3bc) && !UltraFace::find(f, uint16_t(cp))) return 'u'; // micro sign is not in the watch fonts: «us»
    return cp >= 32 && cp < 0xffff && UltraFace::find(f, (uint16_t)cp) ? (uint16_t)cp : '?';
}
inline void append(std::string &s, uint16_t cp) {
    if (cp < 0x80) s += (char)cp;
    else if (cp < 0x800) { s += (char)(0xc0 | cp >> 6); s += (char)(0x80 | (cp & 63)); }
    else { s += (char)(0xe0 | cp >> 12); s += (char)(0x80 | (cp >> 6 & 63)); s += (char)(0x80 | (cp & 63)); }
}
inline std::string clean(const Font &f, const char *s) {
    std::string r;
    const uint8_t *p = (const uint8_t *)s;
    for (size_t n = strlen(s); n;) {
        uint32_t cp;
        const int k = decode(p, n, cp);
        append(r, shown(f, cp));
        p += k; n -= k;
    }
    return r;
}
// Too long: two dots in the middle, the extension stays.
inline std::string middle(const Font &f, const char *s, int maxw) {
    const std::string all = clean(f, s);
    if (UltraMenu::width(f, all.c_str()) <= maxw) return all;
    const size_t dot = all.rfind('.');
    const bool hasExt = dot != std::string::npos && dot > 0 && all.size() - dot <= 8;
    const std::string stem = hasExt ? all.substr(0, dot) : all, ext = hasExt ? all.substr(dot) : std::string();
    std::vector<size_t> at; // starts of the characters of the stem, then its end
    for (size_t i = 0; i < stem.size(); ++i) if (((uint8_t)stem[i] & 0xc0) != 0x80) at.push_back(i);
    at.push_back(stem.size());
    const int n = (int)at.size() - 1;
    for (int keep = n - 1; keep > 0; --keep) {
        const std::string t = stem.substr(0, at[(keep + 1) / 2]) + ".." + stem.substr(at[n - keep / 2]) + ext;
        if (UltraMenu::width(f, t.c_str()) <= maxw) return t;
    }
    return ".." + ext;
}
constexpr size_t kLineBytes = 320; // longest piece one line may consume (bounds the read window)
// One screen line from p (n bytes available). Returns the consumed bytes (incl. line break), 0 only
// for n == 0. Breaks at the last space, else between characters.
inline size_t nextLine(const Font &f, const uint8_t *p, size_t n, int maxw, std::string &out) {
    out.clear();
    size_t i = 0, wordAt = 0, wordOut = 0; // position after the last space
    int w4 = 0;
    uint16_t prev = 0;
    while (i < n) {
        if (p[i] == '\n') return i + 1;
        if (p[i] == '\r') { // CRLF or an old Mac line end
            return i + 1 < n && p[i + 1] == '\n' ? i + 2 : i + 1;
        }
        if (i >= kLineBytes) return i;
        uint32_t cp;
        const int k = decode(p + i, n - i, cp);
        const int times = cp == '\t' ? 4 : 1;
        const uint16_t c = cp == '\t' ? ' ' : shown(f, cp);
        int add = 0;
        uint16_t last = prev;
        for (int t = 0; t < times; ++t) {
            add += (last ? UltraFace::kern(f, last, c) : 0) + UltraMenu::glyphOf(f, c)->adv4;
            last = c;
        }
        if ((w4 + add + 2) / 4 > maxw && !out.empty()) {
            if (c == ' ') return i + k; // the space at the break is not shown
            if (wordAt) { out.resize(wordOut); return wordAt; }
            return i;
        }
        for (int t = 0; t < times; ++t) append(out, c);
        w4 += add;
        prev = last;
        i += k;
        if (c == ' ') { wordAt = i; wordOut = out.size(); }
    }
    return i;
}
} // namespace UltraText
