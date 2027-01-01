#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Metadata reader only. Nothing here configures a radio or interprets payloads.
namespace UltraSub {
// Erhöht: 2 MiB statt 256 KiB. Keine künstliche Begrenzung.
constexpr size_t maxBytes = 2 * 1024 * 1024;
struct Summary {
    uint32_t hz = 0;
    bool raw = false;
    char preset[65] = {}, protocol[49] = {};
    uint32_t dev = 0;                  // FSK deviation in Hz (0 = OOK)
};
inline bool number(const char *s, uint32_t &value) {
    value = 0;
    if (!*s) return false;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return false;
        unsigned digit = *s - '0';
        if (value > (UINT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    return value != 0;
}
// CC1101 registers of a custom preset: "02 0D 15 47 12 04 ... 00 00 <power table>"
inline uint32_t customDev(const uint8_t *s, const uint8_t *e) {
    int mod = 3, dev = 0x47;
    auto hex = [&](int &v) {
        while (s < e && (*s == ' ' || *s == '\t')) ++s;
        v = 0; int k = 0;
        for (; s < e && k < 2; ++s, ++k) {
            const char c = char(*s | 32); const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        return k == 2;
    };
    int a, v;
    while (hex(a) && hex(v) && (a || v)) { if (a == 0x12) mod = v >> 4 & 7; if (a == 0x15) dev = v; }
    if (mod == 3) return 0;                                    // ASK/OOK
    return uint32_t((26000000ULL * (8 + (dev & 7))) << (dev >> 4 & 7) >> 17);
}
inline uint32_t presetDev(const char *p) {
    if (strstr(p, "Ook") || strstr(p, "OOK") || !(strstr(p, "FSK") || strstr(p, "Fsk"))) return 0;
    if (strstr(p, "Dev238")) return 2380;
    if (strstr(p, "Dev12K")) return 12000;
    if (strstr(p, "9_99Kb")) return 19043;
    return 47607;
}
inline const char *inspect(const uint8_t *bytes, size_t n, Summary &info) {
    info = Summary{};
    if (!bytes || !n || n > maxBytes) return "Dateigroesse";
    unsigned seen = 0;
    bool rawData = false, keyData = false;
    uint32_t custom = 0;
    for (size_t i = 0; i < n;) {
        const size_t first = i;
        while (i < n && bytes[i] != '\n') ++i;
        size_t end = i;
        if (i < n) ++i;
        if (end > first && bytes[end-1] == '\r') --end;
        for (size_t k = first; k < end; ++k)
            if ((bytes[k] < 32 && bytes[k] != '\t') || bytes[k] == 127) return "Kein Text";
        if (end == first || bytes[first] == '#') continue;
        size_t sep = first;
        while (sep < end && bytes[sep] != ':') ++sep;
        if (sep == end || sep == first || sep-first > 48) return "Feld ungueltig";
        char field[49] = {};
        memcpy(field, bytes+first, sep-first);
        size_t v = sep+1;
        while (v < end && (bytes[v]==' ' || bytes[v]=='\t')) ++v;
        while (end > v && (bytes[end-1]==' ' || bytes[end-1]=='\t')) --end;
        // Even very long RAW rows stay in the original buffer.
        if (!strcmp(field,"RAW_Data")) { rawData |= end > v; continue; }
        if (!strcmp(field,"Custom_preset_data")) { custom = customDev(bytes+v, bytes+end); continue; }
        if (!strcmp(field,"Key")) { keyData |= end > v; continue; }
        unsigned bit = !strcmp(field,"Filetype") ? 1 : !strcmp(field,"Version") ? 2 :
                       !strcmp(field,"Frequency") ? 4 : !strcmp(field,"Preset") ? 8 :
                       !strcmp(field,"Protocol") ? 16 : 0;
        if (!bit) continue;
        if (seen & bit) return "Doppeltes Feld";
        seen |= bit;
        if (end == v || end-v > 64) return "Feldlaenge";
        char val[65] = {};
        for (size_t k=v; k<end; ++k) {
            if (bytes[k] < 32 || bytes[k] > 126) return "Feldzeichen";
            val[k-v] = char(bytes[k]);
        }
        switch (bit) {
        case 1:
            info.raw = !strcmp(val,"Flipper SubGhz RAW File");
            if (!info.raw && strcmp(val,"Flipper SubGhz Key File")) return "Dateityp";
            break;
        case 2: if (strcmp(val,"1")) return "Version"; break;
        case 4: if (!number(val,info.hz)) return "Frequenz"; break;
        case 8: memcpy(info.preset,val,end-v+1); break;
        case 16:
            if (end-v >= sizeof(info.protocol)) return "Protokolllaenge";
            memcpy(info.protocol,val,end-v+1);
            break;
        }
    }
    if (seen != 31) return "Kopf unvollstaendig";
    info.dev = custom ? custom : presetDev(info.preset);
    if (info.raw != (strcmp(info.protocol,"RAW")==0)) return "Protokollkonflikt";
    if (info.raw ? (!rawData || keyData) : (!keyData || rawData)) return "Datenfeld fehlt/falsch";
    return nullptr;
}
}
