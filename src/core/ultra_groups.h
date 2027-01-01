// E3 (Menü+Design-Plan §2/§3) · menu groups for long module menus. Pure C++ (no Arduino).
// loopOptions() shows the groups instead of the flat list when the menu title has a table here.
// The Bruce menus stay unchanged: picking an item runs its callback and loopOptions returns the
// item's original index, exactly as before.
// Rules: first matching label prefix wins. direct = item stays on the top level. hide = not shown
// (Bruce "Main Menu"/"Back" rows; Back does the same). Unknown labels go to the last group
// ("Weitere"), so a new Bruce entry never disappears. A group with one visible member is shown as
// that item directly. Top level keeps the original order: a group sits at its first member.
#pragma once
#include <string.h>

namespace UltraGroups {
constexpr int direct = -2, hide = -3;
struct Rule { const char *prefix; int group; };
struct Table {
    const char *title;       // menu title or its prefix ("NFC" matches "NFC (ST25R-SPI)")
    const char *const *groups;
    int groupCount;          // last group = "Weitere"
    const Rule *rules;
    int ruleCount;
};

namespace detail {
inline bool starts(const char *s, const char *p) { return s && p && !strncmp(s, p, strlen(p)); }
static const char *const systemGroups[] = {"Design", "Uhr & Zeit", "Bedienung", "Ton & Haptik", "Akku & Energie", "Gerät", "Weitere"};
static const Rule systemRules[] = {
    {"Themen", 0}, {"Schrift", 0}, {"Bilder", 0}, {"Farben", 0}, {"Zifferblatt", 0}, {"Ruheuhr-Motiv", 0}, {"Startbild", 0},
    {"Display & UI", 0}, {"LED Config", 0},
    {"Uhrzeit", 1}, {"Wecker", 1},
    {"Helligkeit", 2}, {"Auszeit", 2}, {"Ausrichtung", 2}, {"Armheben", 2}, {"Module ordnen", 2},
    {"Startmodul", 2}, {"Tastatur", 2}, {"Schnellzugriff", 2}, {"Favoriten", 2},
    {"Vibration", 3}, {"Vibrate", 3}, {"Ton", 3}, {"Lautst", 3}, {"Audio Config", 3},
    {"Ruheuhr", 4}, {"Akkuverlauf", 4}, {"Akkutest", 4}, {"Ruhemodus", 4}, {"Tiefschlaf", 4},
    {"Neustart", 4}, {"Ausschalten", 4}, {"Power", 4},
    {"About", 5}, {"Schnellstart", 5}, {"WLAN beim Start", 5}, {"Erweitert", 5}, {"System Config", 5},
    {"Install App Store", 5}, {"Dev Mode", 5},
    {"Main Menu", hide},
};
static const char *const wifiGroups[] = {"Verbinden", "Analyse", "Netz-Tools", "Tests", "Einstellungen", "Weitere"};
static const Rule wifiRules[] = {
    {"Connect to Wifi", 0}, {"Start WiFi AP", 0}, {"Turn Off WiFi", 0}, {"AP info", 0},
    {"Scan Hosts", 1}, {"Sniffer", 1}, {"Channel Analyzer", 1}, {"Dual Band Analyzer", 1}, {"Jam Detect", 1},
    {"IQ Record", 1},
    {"Listen TCP", 2}, {"Client TCP", 2}, {"SOCKS4 Proxy", 2}, {"TelNET", 2}, {"SSH", 2}, {"Wireguard", 2},
    {"ReverseShell", 2},
    {"Wifi Atks", 3}, {"Evil Portal", 3}, {"NetCut", 3}, {"Responder", 3}, {"Brucegotchi", 3}, {"WiFite", 3},
    {"WiFi Pass Recovery", 3},
    // S21: German labels (wifiLabel below); the Bruce labels above stay valid.
    {"Netz wählen", 0}, {"Hotspot starten", 0}, {"WLAN ausschalten", 0}, {"Netz-Details", 0},
    {"Geräte suchen", 1}, {"Kanalanalyse", 1}, {"2 Bänder messen", 1}, {"Störung erkennen", 1}, {"IQ-Aufnahme", 1},
    {"TCP-Server", 2}, {"TCP-Client", 2}, {"Telnet", 2}, {"WireGuard", 2},
    {"Angriffe", 3}, {"Passwort suchen", 3},
    {"Netzwerkstatus", direct}, {"Netz-Status", direct},
    {"Config", 4}, {"Einstellungen", 4},
    {"Main Menu", hide},
};
static const char *const rfidGroups[] = {"Weitere"};
static const Rule rfidRules[] = {
    {"Tag lesen", direct}, {"Dateien", direct}, {"Scan tags", direct}, {"Write NDEF", direct},
    {"Emulate NDEF", direct},
    {"Read EMV", 0}, {"Read 125kHz", 0}, {"Erase data", 0}, {"Amiibolink", 0}, {"Chameleon", 0},
    {"PN532 BLE", 0}, {"PN532 UART", 0}, {"SRIX", 0}, {"Config", 0},
    {"Main Menu", hide},
};
static const char *const bleGroups[] = {"Tastatur & Präsentieren", "Tests", "Weitere"};
static const Rule bleRules[] = {
    {"BLE Scan", direct}, {"Liri", direct}, {"Media Cmds", direct}, {"Disconnect", direct},
    {"BLE Keyboard", 0}, {"Presenter mode", 0},
    {"Bad BLE", 1}, {"BLE Spam", 1}, {"BLE Suite", 1}, {"iBeacon", 1}, {"Ninebot", 1},
    {"Main Menu", hide},
};
// E3c · «Werkzeuge» (Bruce "Others"): Timer, Wecker, Mikrofon, QR-Codes, Liri direct; rest in «Mehr».
static const char *const toolGroups[] = {"Mehr"};
static const Rule toolRules[] = {
    {"Timer", direct}, {"Wecker", direct}, {"Mikrofon", direct}, {"QR-Codes", direct}, {"Kabel", direct}, {"Liri", direct},
    {"Main Menu", hide},
};
#define ULTRA_GROUP_TABLE(t, g, r) {t, g, int(sizeof(g) / sizeof(*g)), r, int(sizeof(r) / sizeof(*r))}
static const Table tables[] = {
    ULTRA_GROUP_TABLE("System", systemGroups, systemRules),
    ULTRA_GROUP_TABLE("WiFi", wifiGroups, wifiRules),
    ULTRA_GROUP_TABLE("WLAN-Werkzeuge", wifiGroups, wifiRules),
    ULTRA_GROUP_TABLE("NFC", rfidGroups, rfidRules),
    ULTRA_GROUP_TABLE("Bluetooth", bleGroups, bleRules),
    ULTRA_GROUP_TABLE("Werkzeuge", toolGroups, toolRules),
};
#undef ULTRA_GROUP_TABLE
} // namespace detail

// Table for a menu title, or nullptr. Exact title or "<title> (…)"; never the config submenus
// ("WiFi Config", "RFID Config").
inline const Table *find(const char *title) {
    if (!title) return nullptr;
    for (const auto &t : detail::tables) {
        const size_t n = strlen(t.title);
        if (!strncmp(title, t.title, n) && (title[n] == 0 || (title[n] == ' ' && title[n + 1] == '(')))
            return &t;
    }
    return nullptr;
}
// Group index, direct or hide for one label.
inline int groupOf(const Table &t, const char *label) {
    for (int i = 0; i < t.ruleCount; ++i)
        if (detail::starts(label, t.rules[i].prefix)) return t.rules[i].group;
    return t.groupCount - 1; // unknown → "Weitere"
}
// S21 · German text for a Bruce WLAN label; unknown labels stay as they are. Display only: the
// Bruce menu code keeps its own labels, callbacks and order.
inline const char *wifiLabel(const char *label) {
    static const struct { const char *from, *to; } t[] = {
        {"Connect to Wifi", "Netz wählen"}, {"Start WiFi AP", "Hotspot starten"}, {"Turn Off WiFi", "WLAN ausschalten"},
        {"AP info", "Netz-Details"}, {"Wifi Atks", "Angriffe"}, {"Listen TCP", "TCP-Server"},
        {"Client TCP", "TCP-Client"}, {"TelNET", "Telnet"}, {"Wireguard", "WireGuard"},
        {"Channel Analyzer", "Kanalanalyse"}, {"Dual Band Analyzer", "2 Bänder messen"}, {"Jam Detect", "Störung erkennen"},
        {"IQ Record", "IQ-Aufnahme"}, {"Scan Hosts", "Geräte suchen"}, {"WiFi Pass Recovery", "Passwort suchen"},
        {"Config", "Einstellungen"}, {"Netzwerkstatus", "Netz-Status"},
        // Einstellungen
        {"Change MAC", "MAC ändern"}, {"Add Evil Wifi", "Evil-WLAN dazu"}, {"Remove Evil Wifi", "Evil-WLAN entfernen"},
        {"SSH/Telnet Log ON", "Log für SSH/Telnet einschalten"}, {"SSH/Telnet Log OFF", "Log für SSH/Telnet ausschalten"},
        {"Evil Wifi Settings", "Evil-WLAN einstellen"}, {"Hidden Networks:ON", "Versteckte Netze: Ein"},
        {"Hidden Networks:OFF", "Versteckte Netze: Aus"}, {"Back", "Zurück"},
        // Evil-WLAN einstellen
        {"Set Gateway IP", "Gateway-IP"}, {"Password Mode", "Modus Passwort"}, {"Rename /creds", "/creds umbenennen"},
        {"Allow /creds access", "/creds freigeben"}, {"Rename /ssid", "/ssid umbenennen"},
        {"Allow /ssid access", "/ssid freigeben"}, {"Display endpoints", "Endpunkte anzeigen"},
    };
    for (const auto &e : t)
        if (label && !strcmp(label, e.from)) return e.to;
    return label;
}
} // namespace UltraGroups
