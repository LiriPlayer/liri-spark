// liri22 · /SubGHz/Aufnahmen/<NNN TT.MM>/ – one folder per day, number for sorting, date to find it.
// Pure C++ (no Arduino), identical on the watch and in the PC tests. No SD access here.
// Rules: the highest-numbered folder is reused when it carries today's date (or when the clock is
// unknown); otherwise a new folder number+1 is made. Folders without a leading 3-digit number are
// ignored (never renamed or touched). Max. 999 folders.
#pragma once
#include <stdio.h>
#include <string.h>

namespace UltraRecDir {
constexpr int maxNumber = 999;

struct Pick {
    int top = 0, topDay = 0, topMon = 0;
    char topName[40] = {};

    static bool digit(char c) { return c >= '0' && c <= '9'; }
    // "007", "007 20.12" and "007 irgendwas" count as number 7; "7", "0070", "abc" do not.
    void see(const char *name) {
        if (!name || !digit(name[0]) || !digit(name[1]) || !digit(name[2])) return;
        if (name[3] && name[3] != ' ') return;
        if (strlen(name) >= sizeof(topName)) return;
        const int n = (name[0] - '0') * 100 + (name[1] - '0') * 10 + (name[2] - '0');
        if (n < 1 || n <= top) return;
        top = n; topDay = topMon = 0;
        strcpy(topName, name);
        const char *d = name + 3;
        if (strlen(d) == 6 && d[0] == ' ' && digit(d[1]) && digit(d[2]) && d[3] == '.' && digit(d[4]) && digit(d[5])) {
            topDay = (d[1] - '0') * 10 + (d[2] - '0');
            topMon = (d[4] - '0') * 10 + (d[5] - '0');
        }
    }
    // Writes the folder leaf name. False only when all 999 numbers are used.
    bool choose(bool clock, int day, int mon, char *out, size_t cap) const {
        if (!out || cap < 12) return false;
        if (top && (!clock || (topDay == day && topMon == mon))) { snprintf(out, cap, "%s", topName); return true; }
        if (top >= maxNumber) return false;
        if (clock) snprintf(out, cap, "%03d %02d.%02d", top + 1, day, mon);
        else snprintf(out, cap, "%03d", top + 1);
        return true;
    }
};

// File base inside the folder: "<MHz>_<HHMM>", then "_2", "_3" … (clock) or "<MHz>_0001" … (no clock).
inline void base(char *out, size_t cap, const char *mhz, bool clock, int hour, int minute, unsigned i) {
    if (clock && i == 1) snprintf(out, cap, "%s_%02d%02d", mhz, hour, minute);
    else if (clock) snprintf(out, cap, "%s_%02d%02d_%u", mhz, hour, minute, i);
    else snprintf(out, cap, "%s_%04u", mhz, i);
}
} // namespace UltraRecDir
