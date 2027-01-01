// E1 (Menü+Design-Plan §5) · file picker order and labels for Sub-GHz folders.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. No SD access here.
// - /SubGHz: folder "Aufnahmen" first, then other folders A–Z, then files A–Z.
// - /SubGHz/Aufnahmen: day folders "NNN[ TT.MM]" by number, newest first, then other folders A–Z,
//   then files A–Z.
// - Day label: "012 - Heute" only when the clock is set, the folder date is today and it is the
//   highest number; "011 - 20.12." with a date; "010" without. The year is never derived from TT.MM.
#pragma once
#include <stdio.h>
#include <string.h>

namespace UltraPick {
inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline char up(char c) { return (c >= 'a' && c <= 'z') ? char(c - 32) : c; }
inline int cmpNoCase(const char *a, const char *b) {
    for (;; ++a, ++b) {
        const char x = up(*a), y = up(*b);
        if (x != y || !x) return (unsigned char)x - (unsigned char)y;
    }
}
// "007", "007 20.12", "007 irgendwas" → 7; anything else → -1 (same rule as UltraRecDir::Pick::see).
inline int dayNum(const char *n) {
    if (!n || !digit(n[0]) || !digit(n[1]) || !digit(n[2])) return -1;
    if (n[3] && n[3] != ' ') return -1;
    const int v = (n[0] - '0') * 100 + (n[1] - '0') * 10 + (n[2] - '0');
    return v >= 1 ? v : -1;
}
inline bool dayDate(const char *n, int &d, int &m) {
    if (dayNum(n) < 0) return false;
    const char *s = n + 3;
    if (strlen(s) != 6 || s[0] != ' ' || !digit(s[1]) || !digit(s[2]) || s[3] != '.' || !digit(s[4]) ||
        !digit(s[5]))
        return false;
    d = (s[1] - '0') * 10 + (s[2] - '0');
    m = (s[4] - '0') * 10 + (s[5] - '0');
    return d >= 1 && d <= 31 && m >= 1 && m <= 12;
}
// Folders before files, always.
inline bool defaultLess(bool af, const char *a, bool bf, const char *b) {
    if (af != bf) return af;
    return cmpNoCase(a, b) < 0;
}
inline bool recLess(bool af, const char *a, bool bf, const char *b) {
    if (af != bf) return af;
    if (af) {
        const int x = dayNum(a), y = dayNum(b);
        if ((x > 0) != (y > 0)) return x > 0;
        if (x > 0 && x != y) return x > y;
    }
    return cmpNoCase(a, b) < 0;
}
inline bool subLess(bool af, const char *a, bool bf, const char *b) {
    if (af && bf) {
        const bool x = !cmpNoCase(a, "Aufnahmen"), y = !cmpNoCase(b, "Aufnahmen");
        if (x != y) return x;
    }
    return defaultLess(af, a, bf, b);
}
// Writes the label for a day folder; false (out untouched) for anything else.
inline bool dayLabel(const char *name, int topNum, bool clock, int today, int month, char *out, size_t cap) {
    const int n = dayNum(name);
    if (n < 0 || !out || cap < 16) return false;
    int d = 0, m = 0;
    const bool dated = dayDate(name, d, m);
    if (dated && clock && n == topNum && d == today && m == month) snprintf(out, cap, "%03d - Heute", n);
    else if (dated) snprintf(out, cap, "%03d - %02d.%02d.", n, d, m);
    else snprintf(out, cap, "%03d", n);
    return true;
}
} // namespace UltraPick
