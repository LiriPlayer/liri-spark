#pragma once
// What the MeshCore screens know about heard packets: taking a raw packet apart, naming the relays on its
// way, distance and direction. No Arduino, no radio: tested on the PC (vorbereitung/lora/P1-funde).
// Ausfall: no table entry -> only the hash is shown; several entries -> "A oder B", never a guess.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace UltraMC {
struct Packet {
    uint32_t id, time;              // running number, local time
    uint8_t type, direct;           // PAYLOAD_TYPE_*; direct = sent along a given way, not spread
    uint8_t hops, hashSize;         // relays already passed (spread) or still ahead (direct), bytes per relay
    uint8_t way[64];
    int16_t rssi;
    int8_t snr;
    uint8_t len;
};
struct Relay { uint8_t key[4]; int32_t lat, lon; char name[32]; uint8_t type; };
struct Match { int count = 0; Relay first[2]; };   // count also goes on above 2

// Same checks as Dispatcher::tryParsePacket; false = the library throws it away too.
inline bool parsePacket(const uint8_t *raw, size_t len, Packet &p) {
    if (len < 2 || len > 255) return false;
    const uint8_t route = raw[0] & 3;
    size_t i = 1;
    if (raw[0] >> 6) return false;                 // unknown packet version
    if (route == 0 || route == 3) i += 4;          // region codes
    if (i >= len) return false;
    const uint8_t pl = raw[i++];
    const size_t size = (pl >> 6) + 1, bytes = (pl & 63) * size;
    if (size == 4 || bytes > sizeof p.way || i + bytes > len) return false;
    p.type = (raw[0] >> 2) & 15;
    p.direct = route >= 2;
    p.hops = pl & 63; p.hashSize = (uint8_t)size; p.len = (uint8_t)len;
    memset(p.way, 0, sizeof p.way);
    memcpy(p.way, raw + i, bytes);
    return true;
}
inline bool wayHasRelays(const Packet &p) { return p.hops && p.type != 9; }   // trace: the way holds signal values

inline const char *packetName(uint8_t type) {
    switch (type) {
        case 0: return "Abfrage";
        case 1: return "Antwort";
        case 2: return "Private Nachricht";
        case 3: return "Best\xC3\xA4tigung";
        case 4: return "Vorstellung";
        case 5: return "Kanalnachricht";
        case 6: return "Kanaldaten";
        case 7: return "Anonyme Abfrage";
        case 8: return "Weg-Antwort";
        case 9: return "Wegmessung";
        case 10: return "Teilpaket";
        case 11: return "Steuerpaket";
        case 15: return "Eigenes Format";
        default: return "Unbekannt";
    }
}

inline void addMatch(Match &m, const Relay &r) {   // the same device from two sources counts once
    for (int i = 0; i < m.count && i < 2; ++i) if (!memcmp(m.first[i].key, r.key, 4)) return;
    if (m.count < 2) m.first[m.count] = r;
    ++m.count;
}
// Table: see tabelle.py. Entries are sorted by key.
class RelayTable {
    const uint8_t *b; size_t n = 0, names = 0;
    static constexpr size_t kRow = 16;
    static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
    static int32_t i32(const uint8_t *p) { return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }
public:
    RelayTable(const uint8_t *blob, size_t size) : b(blob) {
        if (size < 4) return;
        const size_t rows = u16(blob), text = u16(blob + 2);
        if (4 + rows * kRow + text == size) { n = rows; names = text; }
    }
    size_t size() const { return n; }
    void find(const uint8_t *hash, size_t bytes, Match &m) const {
        if (bytes < 1 || bytes > 4) return;
        size_t lo = 0, hi = n;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (memcmp(b + 4 + mid * kRow, hash, bytes) < 0) lo = mid + 1; else hi = mid;
        }
        for (; lo < n && !memcmp(b + 4 + lo * kRow, hash, bytes); ++lo) {
            const uint8_t *r = b + 4 + lo * kRow;
            Relay x{};
            memcpy(x.key, r, 4);
            x.lat = i32(r + 4); x.lon = i32(r + 8); x.type = r[15];
            const size_t at = u16(r + 12), len = r[14] < 31 ? r[14] : 31;
            if (at + len <= names) memcpy(x.name, b + 4 + n * kRow + at, len);
            addMatch(m, x);
        }
    }
};

// Degrees * 1e6. km and direction in degrees from north.
inline float distanceKm(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, int *bearing = nullptr) {
    const double rad = 3.14159265358979 / 180e6;
    const double a = lat1 * rad, c = lat2 * rad, d = ((double)lon2 - lon1) * rad;
    if (bearing) {
        const double w = atan2(sin(d) * cos(c), cos(a) * sin(c) - sin(a) * cos(c) * cos(d)) * 180 / 3.14159265358979;
        *bearing = ((int)lround(w) + 360) % 360;
    }
    const double s = sin((c - a) / 2), t = sin(d / 2), h = s * s + cos(a) * cos(c) * t * t;
    return (float)(12742.0 * asin(sqrt(h > 1 ? 1 : h)));
}
inline const char *compass(int bearing) {
    static const char *const k[8] = {"N", "NO", "O", "SO", "S", "SW", "W", "NW"};
    return k[((bearing + 22) / 45) & 7];
}
} // namespace UltraMC
