#pragma once
// Liri Spark P3: standard pictures for /LiriSpark/start and /LiriSpark/zifferblatt.
// Pure core (no SD, no network): parses the release list and decides per file
// what to do. Also compiled by the PC tests. Rules:
//  - only files listed in our own record (/LiriSpark/standard.txt) may ever be
//    replaced, and only if they are still unchanged (same SHA-256 as recorded);
//  - a file of the same name that is not ours (or was changed) is never touched;
//  - every download is checked against size + SHA-256 before it replaces anything.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace UltraStd {
static constexpr int kMaxEntries = 32; // E4: 8 themes x 2 orientations x 2 folders
static constexpr uint32_t kMaxSize = 512 * 1024; // same limit as UltraPics::kMaxFile
struct Entry {
    char folder[12] = {0}; // "start" | "zifferblatt"
    char name[41] = {0};   // plain file name, .jpg/.jpeg
    char sha[65] = {0};    // lower-case hex
    uint32_t size = 0;
};
struct List {
    Entry e[kMaxEntries];
    int n = 0;
    const char *err = nullptr;
};
// Lower-case compare (FAT names are case-insensitive).
static inline int strcasecmp_(const char *a, const char *b) {
    for (;; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
}
static inline bool hex64(const char *s, size_t n) {
    if (n != 64) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
static inline bool nameOk(const char *s, size_t n) {
    if (n < 5 || n > 40 || s[0] == '.') return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-' || c == '.';
        if (!ok) return false;
    }
    auto ends = [&](const char *e) {
        const size_t k = strlen(e);
        if (n < k) return false;
        for (size_t i = 0; i < k; ++i) {
            char c = s[n - k + i];
            if (c >= 'A' && c <= 'Z') c += 32;
            if (c != e[i]) return false;
        }
        return true;
    };
    return ends(".jpg") || ends(".jpeg");
}
// Format (text, '\n' or "\r\n"):
//   LSB1
//   <sha256-hex> <size> <start|zifferblatt>/<name>
// '#' lines and empty lines are ignored. Any bad line rejects the whole list.
static inline List parse(const char *text, size_t len) {
    List r;
    size_t i = 0;
    bool head = false;
    while (i < len) {
        size_t j = i;
        while (j < len && text[j] != '\n') ++j;
        size_t k = j;
        if (k > i && text[k - 1] == '\r') --k;
        const char *l = text + i;
        const size_t n = k - i;
        i = j + 1;
        if (!n || l[0] == '#') continue;
        if (!head) {
            if (n != 4 || memcmp(l, "LSB1", 4)) { r.err = "Liste ungültig"; r.n = 0; return r; }
            head = true;
            continue;
        }
        if (r.n >= kMaxEntries) { r.err = "Liste zu lang"; r.n = 0; return r; }
        // sha
        const char *sp1 = (const char *)memchr(l, ' ', n);
        if (!sp1 || !hex64(l, sp1 - l)) { r.err = "Liste ungültig"; r.n = 0; return r; }
        const char *rest = sp1 + 1;
        const size_t rn = n - (rest - l);
        const char *sp2 = (const char *)memchr(rest, ' ', rn);
        if (!sp2 || sp2 == rest || sp2 - rest > 7) { r.err = "Liste ungültig"; r.n = 0; return r; }
        uint32_t size = 0;
        for (const char *p = rest; p < sp2; ++p) {
            if (*p < '0' || *p > '9') { r.err = "Liste ungültig"; r.n = 0; return r; }
            size = size * 10 + (*p - '0');
        }
        if (!size || size > kMaxSize) { r.err = "Liste ungültig"; r.n = 0; return r; }
        const char *path = sp2 + 1;
        const size_t pn = n - (path - l);
        const char *slash = (const char *)memchr(path, '/', pn);
        if (!slash) { r.err = "Liste ungültig"; r.n = 0; return r; }
        const size_t fn = slash - path, nn = pn - fn - 1;
        const bool fok = (fn == 5 && !memcmp(path, "start", 5)) || (fn == 11 && !memcmp(path, "zifferblatt", 11));
        char nm[41] = {0};
        if (!fok || nn > 40) { r.err = "Liste ungültig"; r.n = 0; return r; }
        memcpy(nm, slash + 1, nn);
        if (!nameOk(nm, nn)) { r.err = "Liste ungültig"; r.n = 0; return r; }
        Entry &e = r.e[r.n];
        memcpy(e.folder, path, fn);
        memcpy(e.name, nm, nn + 1);
        memcpy(e.sha, l, 64);
        e.size = size;
        for (int q = 0; q < r.n; ++q)
            if (!strcmp(r.e[q].folder, e.folder) && !strcasecmp_(r.e[q].name, e.name)) {
                r.err = "Liste doppelt";
                r.n = 0;
                return r;
            }
        ++r.n;
    }
    if (!head) { r.err = "Liste leer"; r.n = 0; }
    return r;
}
enum Action : uint8_t {
    Keep,      // already present and correct
    Fetch,     // missing on SD -> download
    Update,    // ours, unchanged, but release has a newer file -> download and replace
    Foreign,   // same name exists but is not ours (or was changed by the user) -> never touch
};
// have: SHA-256 of the file now on SD ("" = missing); recorded: SHA-256 in our
// record for this path ("" = not ours).
static inline Action decide(const Entry &e, const char *have, const char *recorded) {
    if (!have || !have[0]) return Fetch;
    if (!strcmp(have, e.sha)) return Keep;
    if (recorded && recorded[0] && !strcmp(have, recorded)) return Update;
    return Foreign;
}
} // namespace UltraStd
