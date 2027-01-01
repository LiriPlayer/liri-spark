#include <../../espressif__qrcode/include/qrcode.h>
#include "ultra_spark_keys.inc"
#include "core/mykeyboard.h"
#include "modules/lora/ultra_meshcore.h"
#include "ultra_activity.h"
namespace UltraDp {
static String meshClock(uint32_t t) {
    const time_t v = t, now = time(nullptr);
    struct tm a, b;
    gmtime_r(&v, &a); gmtime_r(&now, &b);
    char s[16];
    if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(s, sizeof s, "%02d:%02d", a.tm_hour, a.tm_min);
    else snprintf(s, sizeof s, "%02d.%02d. %02d:%02d", a.tm_mday, a.tm_mon + 1, a.tm_hour, a.tm_min);
    return s;
}
static String chatReadable(const String &text) {
    String out;
    for(int i=0;i<int(text.length());) {
        int e=nextChar(text,i);
        String c=text.substring(i,e);
        const uint8_t *p=(const uint8_t*)c.c_str();
        if(c=="🙂" || c=="😊" || c=="😀") out+=":)";
        else if(c=="😂") out+=":D";
        else if(c=="👍") out+="[OK]";
        else if(c=="❤") out+="<3";
        else if(c=="️" || c=="‍") {}
        else if(e-i>=4) out+="[Emoji]";
        else if(c=="\n" || c=="ß" || c=="§" || c=="ç" || c=="ù" || c=="£" || c=="µ" || c=="¨" || UltraFace::find(UltraType::font(F_SUB),UltraMenu::nextCp(p))) out+=c;
        else out+="?";
        i=e;
    }
    return out;
}
static String meshWrap(const String &text, int room) {   // words to lines, long words are cut at a character
    String out, row, word;
    auto put = [&]() {
        const String both = row.length() ? row + " " + word : word;
        if (UltraOv::textW(both.c_str(), F_SUB) <= room) row = both;
        else { if (row.length()) { out += row; out += '\n'; } row = word; }
        word = "";
    };
    for (size_t i = 0; i < text.length();) {
        size_t n = 1;
        while (i + n < text.length() && (uint8_t(text[i + n]) & 0xC0) == 0x80) ++n;
        const String c = text.substring(i, i + n);
        i += n;
        if (c == " " || c == "\n") {
            if (word.length()) put();
            if(c=="\n") {out+=row; out+='\n'; row="";}
            continue;
        }
        if (UltraOv::textW((word + c).c_str(), F_SUB) > room) put();
        word += c;
    }
    if (word.length()) put();
    return out + row;
}
static bool meshType(const String &before, int room, const char *title, String &out) {
    rawOn(false);
    UltraOv::end();
    const String s = keyboard(before, room, title);
    if (s == "\x1B" || ultraStopping() || returnToMenu) return false;
    out = s;
    out.trim();
    return out.length() > 0;
}
static const char *meshState(const UltraMC::Msg &m) {
    switch (m.state) {
        case UltraMC::Queued: case UltraMC::Waiting: return "Wird gesendet";
        case UltraMC::Confirmed: return "Angekommen";
        case UltraMC::Failed: return "Nicht best\xC3\xA4tigt";
        default: return m.quiet && !m.repeats ? "Gesendet \xC2\xB7 kein Relais geh\xC3\xB6rt" : "Gesendet";
    }
}
struct MeshLive {   // the open list is built again when something new arrives
    uint32_t seen = UltraMC::revision();
    MeshLive() { chooseTick = [this]() { return UltraMC::revision() != seen; }; }
    ~MeshLive() { chooseTick = nullptr; }
};
static void meshSend(bool direct, const uint8_t key[8], const String &start) {
    String text;
    if (!meshType(start, UltraMC::maxText(direct), "Nachricht", text)) return;
    if (const char *e = UltraMC::send(direct, key, text)) displayError(e, true);
}
static void meshWay(const String &from, const uint8_t *way, int hops, int size, int rssi);
static void meshMessage(const UltraMC::Msg &m) {
    const int room = sw() - 60 - 30;
    String hint = chatReadable(m.text);
    hint.replace("\n"," ");
    hint = UltraText::middle(UltraType::font(F_SUB),hint.c_str(),room).c_str();
    hint+="\n \n";
    if (!m.mine) hint += m.hops ? String(m.hops) + (m.hops == 1 ? " Relais" : " Relais") + " \xC2\xB7 SNR " + String(m.snr) + " dB" : "Direkt geh\xC3\xB6rt \xC2\xB7 SNR " + String(m.snr) + " dB";
    else hint += String(meshState(m)) + (m.repeats ? " \xC2\xB7 " + String(m.repeats) + "x weitergeleitet" : String());
    const bool again = m.mine && m.state == UltraMC::Failed;
    int size = 0;
    const auto by = m.mine && !again ? UltraMC::carriers(m.id, size) : std::vector<uint8_t>();
    if (by.size()) {
        while (panel("MeshCore \xC2\xB7 " + meshClock(m.time), "Ich", 0, "", hint, "Relais ansehen", iNext, false) == 1) meshWay("Weitergeleitet", by.data(), by.size() / size, size, 0);
        return;
    }
    const char *button = again ? "Nochmals senden" : m.mine ? nullptr : "Antworten";
    if (panel("MeshCore \xC2\xB7 " + meshClock(m.time), m.mine ? String("Ich") : chatReadable(m.from), 0, "", hint, button, again ? iRestart : iSend, false) != 1) return;
    if (again) { if (const char *e = UltraMC::send(m.direct, m.key, m.text)) displayError(e, true); }
    else meshSend(m.direct, m.key, m.direct ? String() : "@[" + String(m.from) + "] ");
}

static String meshHex(const uint8_t *b, size_t n) {
    String s;
    char h[3];
    while (n--) { snprintf(h, sizeof h, "%02x", *b++); s += h; }
    return s;
}
static String meshFar(int32_t lat, int32_t lon) {   // "12 km NO" from the last known own place, empty = one is unknown
    int32_t la, lo;
    uint32_t when;
    if ((!lat && !lon) || !UltraMC::position(la, lo, when)) return "";
    int dir;
    const float km = UltraMC::distanceKm(la, lo, lat, lon, &dir);
    return String(km, km < 10 ? 1 : 0) + " km " + UltraMC::compass(dir);
}
static String meshRelays(int n) { return n ? String(n) + " Relais" : String("direkt"); }
static void meshWay(const String &from, const uint8_t *way, int hops, int size, int rssi) {   // first relay = next to the sender
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<Row> rows;
        for (int i = 0; i < hops; ++i) {
            const UltraMC::Match m = UltraMC::relay(way + i * size, size);
            String sub = meshHex(way + i * size, size);
            if (m.count == 1) { const String far = meshFar(m.first[0].lat, m.first[0].lon); if (far.length()) sub += " \xC2\xB7 " + far; }
            if (rssi && i == hops - 1) sub += " \xC2\xB7 " + String(rssi) + " dBm";
            rows.push_back({iMeter, m.count == 0 ? String("Unbekannt") : m.count == 1 ? String(m.first[0].name) : m.count == 2 ?
                            String(m.first[0].name) + " oder " + m.first[1].name : String(m.count) + " m\xC3\xB6gliche Relais", sub, 0});
        }
        const int a = listScreen("Weg", from, rows, focus);
        if (a < 0) return;
        focus = a;
        const uint8_t *h = way + a * size;
        const UltraMC::Match m = UltraMC::relay(h, size);
        String hint = "Relais " + String(a + 1) + " von " + String(hops) + " \xC2\xB7 Kennung " + meshHex(h, size) + "\n";
        if (m.count == 1) {
            const UltraMC::Relay &r = m.first[0];
            const String far = meshFar(r.lat, r.lon);
            if (r.lat || r.lon) hint += String(r.lat / 1e6, 4) + ", " + String(r.lon / 1e6, 4) + "\n";
            hint += far.length() ? far + " von deinem letzten Ort" : r.lat || r.lon ? String("Eigener Ort unbekannt") : String("Standort nicht bekannt");
        } else if (m.count == 2) hint += String(m.first[0].name) + "\noder " + m.first[1].name;
        else hint += m.count ? "Die Kennung passt zu " + String(m.count) + " Relais." : String("Nicht in der Karte.");
        if (rssi && a == hops - 1) hint += "\nVon hier empfangen: " + String(rssi) + " dBm";
        panel("Weg", m.count == 1 ? String(m.first[0].name) : String("Relais"), iMeter, "", hint, nullptr, 0, false);
    }
}
static String meshName(const uint8_t *key, size_t n) {
    const UltraMC::Match m = UltraMC::relay(key, n);
    return m.count == 1 ? String(m.first[0].name) : "Repeater " + meshHex(key, 4);
}
static String meshAgo(uint32_t s) { return s < 60 ? String("gerade eben") : s < 3600 ? "vor " + String(s / 60) + " min" : s < 86400 ? "vor " + String(s / 3600) + " h" : "vor " + String(s / 86400) + " Tagen"; }
static void meshNeighbours(const UltraMC::RepeaterInfo &r, const String &name) {
    std::vector<Row> rows;
    for (auto &x : r.list) rows.push_back({iMeter, meshName(x.key, 4), "SNR " + String(x.snr, 1) + " dB \xC2\xB7 " + meshAgo(x.ago), 0});
    int f = -1;
    while (!returnToMenu && !ultraStopping() && (f = listScreen(name, r.neighbours > (int)rows.size() ? "St\xC3\xA4rkste Nachbarn" : "Nachbarn", rows, f)) >= 0) {
        const UltraMC::Match m = UltraMC::relay(r.list[f].key, 4);
        const String far = m.count == 1 ? meshFar(m.first[0].lat, m.first[0].lon) : String();
        panel("Nachbar", rows[f].title, iMeter, "", rows[f].sub + "\nKennung " + meshHex(r.list[f].key, 4) + (far.length() ? "\n" + far + " von deinem letzten Ort" : String()), nullptr, 0, false);
    }
}
static void meshAsk(const uint8_t pub[32], const String &name, bool direct) {   // sends only after a tap on the button
    bool mine = !memcmp(UltraMC::asked().pub, pub, 32);
    while (!returnToMenu && !ultraStopping()) {
        const uint32_t seen = UltraMC::revision();
        const UltraMC::RepeaterInfo r = mine ? UltraMC::asked() : UltraMC::RepeaterInfo();
        if (r.busy()) {
            chooseTick = [seen]() { return UltraMC::revision() != seen; };
            if (panelLive("Repeater", name, iMeter, "Fragt an", r.step == r.Login ? "Anmeldung als Gast" : r.step == r.Status ? "Status" : "Nachbarn") == Refresh) continue;
            return;
        }
        if (r.step == r.Done) {
            const uint32_t h = r.upSeconds / 3600;
            const String hint = "Akku " + String(r.milliVolt / 1000.f, 2) + " V\nL\xC3\xA4uft seit " + (h < 48 ? String(h) + " h" : String(h / 24) + " Tagen") +
                "\nEmpfangen " + String(r.received) + " \xC2\xB7 gesendet " + String(r.sent) + "\nGrundrauschen " + String(r.noise) + " dBm\n" +
                (r.neighbours < 0 ? String("Nachbarn: keine Antwort") : String(r.neighbours) + (r.neighbours == 1 ? " Nachbar" : " Nachbarn"));
            if (panel("Repeater", name, 0, "", hint, r.list.empty() ? "Nochmals abfragen" : "Nachbarn ansehen", r.list.empty() ? iRestart : iNext, false) != 1) return;
            if (!r.list.empty()) { meshNeighbours(r, name); continue; }
        } else if (r.step == r.Silent) {
            if (panel("Repeater", name, iMeter, "Keine Antwort", "Ausser Reichweite\noder kein Gastzugang.", "Nochmals", iRestart, false) != 1) return;
        } else if (panel("Repeater", name, iMeter, "Abfragen", "Als Gast ohne Passwort.\nSendet bis zu 4 kurze Pakete.", "Abfragen", iSend, false) != 1) return;
        if (const char *e = UltraMC::ask(pub, direct)) displayError(e, true); else mine = true;
    }
}
static void meshNearby() {
    uint8_t last[32] = {};
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const bool busy = UltraMC::discovering();
        const uint32_t seen = UltraMC::revision();
        const auto list = UltraMC::nearby();
        std::vector<Row> rows = {{iSend, busy ? "Sucht ..." : "Jetzt suchen", busy ? "Antworten kommen in Sekunden" : list.empty() ? "Sendet 1 kurzes Paket" : String(list.size()) + " gefunden", 0}};
        for (auto &n : list) {
            if (focus > 0 && !memcmp(n.pub, last, 32)) focus = rows.size();
            rows.push_back({iMeter, meshName(n.pub, 4), "Mich " + String(n.snrOut, 1) + " \xC2\xB7 ihn " + String(n.snrIn, 1) + " dB", 0});
        }
        chooseTick = [seen, busy]() { return UltraMC::revision() != seen || (busy && !UltraMC::discovering()); };
        const int a = listScreen("MeshCore", "Wer h\xC3\xB6rt mich?", rows, focus);
        chooseTick = nullptr;
        if (a == kListRefresh) continue;
        if (a < 0) return;
        focus = a;
        if (!a) { if (!busy) if (const char *e = UltraMC::discover()) displayError(e, true); continue; }
        memcpy(last, list[a - 1].pub, 32);
        meshAsk(list[a - 1].pub, rows[a].title, true);
    }
}
static void meshPacket(const UltraMC::Packet &p) {
    const bool way = UltraMC::wayHasRelays(p);
    String hint = String(p.len) + " Bytes \xC2\xB7 " + (p.direct ? "fester Weg" : "an alle verteilt") + "\n";
    if (p.type == 9) hint += "Signalwerte statt Relais im Weg\n";
    else if (p.direct) hint += way ? "Noch " + meshRelays(p.hops) + " vor sich\n" : String("Letzter Abschnitt\n");
    else hint += way ? "\xC3\x9C" "ber " + meshRelays(p.hops) + "\n" : String("Direkt geh\xC3\xB6rt\n");
    hint += String(p.rssi) + " dBm \xC2\xB7 SNR " + String(p.snr) + " dB" + (way && !p.direct ? "\nSignal vom letzten Relais" : "");
    while (panel("Paket \xC2\xB7 " + meshClock(p.time), UltraMC::packetName(p.type), iWave, "", hint, way && !p.direct ? "Weg ansehen" : nullptr, iNext, false) == 1)
        meshWay(UltraMC::packetName(p.type), p.way, p.hops, p.hashSize, p.rssi);
}
static void meshPackets() {
    uint32_t focusId = 0;
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const uint32_t seen = UltraMC::packetRevision();
        const auto list = UltraMC::packets();
        if (list.empty()) {
            chooseTick = [seen]() { return UltraMC::packetRevision() != seen; };
            if (panelLive("MeshCore", "Pakete", iWave, "Noch keine", "Hier erscheint jedes Paket,\ndas die Uhr h\xC3\xB6rt.") == Refresh) continue;
            return;
        }
        std::vector<Row> rows = {{iInfo, "Nach Art", "Seit dem Start", 0}};
        for (auto &p : list) {
            if (p.id == focusId) focus = rows.size();
            rows.push_back({iWave, String(UltraMC::packetName(p.type)) + " \xC2\xB7 " + meshClock(p.time),
                            (p.direct ? String("fester Weg") : p.type == 9 ? String("Messung") : meshRelays(p.hops)) + " \xC2\xB7 " + String(p.rssi) + " dBm", 0});
        }
        chooseTick = [seen]() { return UltraMC::packetRevision() != seen; };
        const int a = listScreen("MeshCore", "Pakete", rows, focus);
        chooseTick = nullptr;
        if (a == kListRefresh) continue;
        if (a < 0) return;
        focus = a; focusId = a ? list[a - 1].id : 0;
        if (a) { meshPacket(list[a - 1]); continue; }
        uint32_t n[16];
        UltraMC::packetCounts(n);
        std::vector<Row> kinds;
        for (int t = 0; t < 16; ++t) if (n[t]) kinds.push_back({iWave, UltraMC::packetName(t), String(n[t]), 0});
        for (int f = -1; !returnToMenu && !ultraStopping() && (f = listScreen("Pakete", "Nach Art", kinds, f)) >= 0;) {}
    }
}
static const char *meshKind(int type) { return type == 2 ? "Repeater" : type == 3 ? "Raum" : type == 4 ? "Sensor" : "Ger\xC3\xA4t"; }
#include "ultra_chat.inc"
static void meshPeers() {
    int peerTop=0;
    while (!returnToMenu && !ultraStopping()) {
        MeshLive live;
        const auto list = UltraMC::peers(false);
        std::vector<Row> rows;
        for (auto &p : list)
            rows.push_back({iMeter,p.name,meshClock(p.heard)+(p.hops==255?String():" · "+meshRelays(p.hops)),0});
        if(rows.empty()) {
            if(panelLive("MeshCore","Gehörte Geräte",iMeter,"Noch kein Gerät","Warte auf ein Signal oder nutze\n«Wer hört mich?» im Funkmenü.")==Refresh) continue;
            return;
        }
        int a=chatList("MeshCore","Gehörte Geräte",rows,peerTop);
        chooseTick=nullptr;
        if(a==kListRefresh) continue;
        if(a<0) return;
        const auto p=list[a];
        const String far = meshFar(p.lat, p.lon);
        static const uint8_t none[32] = {};
        const bool canAsk = p.type == 2 && memcmp(p.pub, none, 32);
        for (int f = 0; canAsk && !returnToMenu && !ultraStopping();) {
            std::vector<Row> todo = {{iInfo, "Angaben", "Geh\xC3\xB6rt " + meshClock(p.heard), 0}, {iSend, "Abfragen", "Akku, Laufzeit, Nachbarn", 0}};
            if (p.hops && p.hops != 255) todo.push_back({iNext, "Weg ansehen", String(p.hops) + " Relais", 0});
            f = listScreen("Repeater", p.name, todo, f);
            if (f < 0) break;
            if (f == 1) meshAsk(p.pub, p.name, !p.hops);
            else if (f == 2) meshWay(p.name, p.way, p.hops, p.hashSize, p.rssi);
            else panel("MeshCore", p.name, iMeter, meshKind(p.type), "Geh\xC3\xB6rt " + meshClock(p.heard) + "\n" + (p.hops ? String(p.hops) + " Relais dazwischen" : String("Direkt geh\xC3\xB6rt")) +
                       (far.length() ? " \xC2\xB7 " + far : String()) + "\n" + String(p.rssi) + " dBm \xC2\xB7 SNR " + String(p.snr) + " dB" +
                       (p.hops ? "\nSignal vom letzten Relais" : "") + "\nKennung " + meshHex(p.key, 4), nullptr, 0, false);
        }
        if (canAsk) continue;
        while (panel("MeshCore", p.name, iMeter, meshKind(p.type), "Geh\xC3\xB6rt " + meshClock(p.heard) + "\n" + (p.hops ? String(p.hops) + " Relais dazwischen" : String("Direkt geh\xC3\xB6rt")) + (far.length() ? " \xC2\xB7 " + far : String()) +
              "\n" + String(p.rssi) + " dBm \xC2\xB7 SNR " + String(p.snr) + " dB" + (p.hops ? "\nSignal vom letzten Relais" : "") + "\nKennung " + meshHex(p.key, 4),
              p.hops && p.hops != 255 ? "Weg ansehen" : nullptr, iNext, false) == 1) meshWay(p.name, p.way, p.hops, p.hashSize, p.rssi);
    }
}
static void meshStatus() {
    while (!returnToMenu && !ultraStopping()) {
        const UltraMC::Stats s = UltraMC::stats();
        String hint = "869,618 MHz \xC2\xB7 62,5 kHz \xC2\xB7 SF8 \xC2\xB7 CR8\n";
        hint += "Empfangen " + String(s.rx) + " \xC2\xB7 defekt " + String(s.bad) + "\n";
        hint += "Gesendet " + String(s.tx) + " \xC2\xB7 " + String(s.airMs / 1000) + " s Sendezeit\n";
        hint += "Grundrauschen " + String(s.noise) + " dBm\n";
        hint += s.rx ? "Zuletzt " + String(s.lastRssi) + " dBm \xC2\xB7 SNR " + String(s.lastSnr) + " dB\n" : String("Noch kein Paket geh\xC3\xB6rt\n");
        hint += "L\xC3\xA4uft seit " + String(s.minutes) + " min \xC2\xB7 Kennung " + s.self;
        const uint32_t until = millis() + 5000;
        chooseTick = [until]() { return int32_t(millis() - until) > 0; };
        if (panelLive("MeshCore", "Funkstatus", iMeter, "", hint) != Refresh) return;
    }
}
static void meshPhone() {
    while (!returnToMenu && !ultraStopping()) {
        const bool on = UltraMC::phone();
        const String hint = on ? "In der App MeshCore-" + UltraMC::myName() + "\nw\xC3\xA4hlen\nund diese PIN eingeben:\n" + String(UltraMC::pin())
                               : String("Verbindet die Uhr per Bluetooth\nmit den MeshCore-Apps am Handy.\nMeshCore l\xC3\xA4uft dann immer mit.");
        const uint32_t seen = UltraMC::revision();
        chooseTick = [seen]() { return UltraMC::revision() != seen; };
        const int a = panel("MeshCore", "Handy-App", iRadio, UltraMC::phoneText(), hint, on ? "Ausschalten" : "Einschalten", on ? iStop : iPlay, false);
        chooseTick = nullptr;
        if (a == Refresh) continue;
        if (a != 1) return;
        if (!UltraMC::setPhone(!on)) displayError("Speicherfehler", true);
    }
}
static void meshTools() {
    int focus=0;
    while (!returnToMenu && !ultraStopping()) {
        MeshLive live;
        const auto s=UltraMC::stats();
        const int others=UltraMC::peers(false).size();
        std::vector<Row> rows;
        rows.push_back({iMeter, "Geh\xC3\xB6rte Ger\xC3\xA4te", String(others), 0});
        rows.push_back({iWave, "Pakete", s.rx ? String(s.rx) + " empfangen" : String("Noch keine"), 0});
        rows.push_back({iMeter, "Wer h\xC3\xB6rt mich?", "Direkte Repeater suchen", 0});
        rows.push_back({iSend, "Mich vorstellen", "Name " + UltraMC::myName(), 0});
        rows.push_back({iInfo,"Alles gelesen","Auch stumme Chats",0});
        const bool stay = UltraMC::background();
        rows.push_back({iRestart, "Im Hintergrund h\xC3\xB6ren", stay ? "Ein" : "Aus", 0});
        rows.push_back({iRadio, "Handy-App", UltraMC::phoneText(), 0});
        rows.push_back({iInfo, "Funkstatus", s.rx ? String(s.rx) + " Pakete empfangen" : String("H\xC3\xB6rt zu"), 0});
        const int a = chatList("MeshCore","Funk & Einstellungen",rows,focus);
        chooseTick = nullptr;
        if (a == kListRefresh) continue;
        if (a < 0) return;
        if (a == 0) meshPeers();
        else if (a == 1) meshPackets();
        else if (a == 2) meshNearby();
        else if (a == 3) {
            if (panel("MeshCore", "Vorstellen", iSend, UltraMC::myName(), "Sendet deinen Namen und deine\nKennung ins \xC3\xB6" "ffentliche Netz.\nDanach k\xC3\xB6nnen dir andere schreiben.", "Senden", iSend, false) == 1)
                if (const char *e = UltraMC::advert(true)) displayError(e, true);
        } else if (a == 4) {
            if(panel("MeshCore","Alles gelesen",iInfo,"Alle Chats markieren?","Auch stumme Chats und Gruppen.","Markieren",iInfo,false)==1)
                UltraMC::markAllRead();
        }
        else if (a == 5) { if (!UltraMC::setBackground(!stay)) displayError("Speicherfehler", true); }
        else if (a == 6) meshPhone();
        else meshStatus();
    }
}
#include "ultra_mesh_home.inc"
} // namespace UltraDp
void ultraMeshCore() {
    if (const char *e = UltraMC::start()) { displayError(e, true); return; }
    {
        RunningActivity live(Activity::Chat);
        UltraMC::screen(true);
        UltraDp::meshHome();
        UltraMC::screen(false);
        UltraDp::chooseTick = nullptr;
    }
    if (!UltraMC::background() && !UltraMC::phone()) UltraMC::stop();
    UltraOv::end();
    ultraHideMenu();
}
void ultraMeshLabel(std::vector<Option> &rows) {   // LoRa menu, before every showing
    const unsigned n = UltraMC::unread();
    for (auto &o : rows) if (String(o.label).startsWith("MeshCore")) o.label = n ? "MeshCore \xC2\xB7 " + String(n) + " neu" : String("MeshCore");
}
void ultraMeshUsb(const String &what) {   // USB tests: "nav mesh:test" (nothing radiated), "nav mesh:stat"
    if (UltraMC::usb(what)) return;
    if (what == "counts") {
        for(auto &c:UltraMC::channels()) Serial.printf("[Chat] %u Nachrichten\n",unsigned(UltraMC::messages(false,c.key).size()));
        return;
    }
    if (what == "test") { UltraMC::selfTest(); return; }
    if (what == "sim1" || what == "sim0") { const char *e = UltraMC::simulate(what == "sim1"); Serial.printf("[Sim] %s: %s\n", what.c_str(), e ? e : "ok"); return; }
    if (what.startsWith("say:")) {  // only in the simulation: "_" = space, first channel
        String t = what.substring(4);
        t.replace("_", " ");
        const auto ch = UltraMC::channels();
        const char *e = !UltraMC::simulating() || ch.empty() ? "nur in der Simulation" : UltraMC::send(false, ch[0].key, t);
        Serial.printf("[Sim] say %s\n", e ? e : "ok");
        return;
    }
    if (what.startsWith("rx:")) {   // rx:<snr>:<rssi>:<hex>
        const int a = what.indexOf(':', 3), b = a < 0 ? -1 : what.indexOf(':', a + 1);
        Serial.printf("[Sim] rx %s\n", b > 0 && UltraMC::simulated(what.c_str() + b + 1, what.substring(3, a).toFloat(), what.substring(a + 1, b).toFloat()) ? "ok" : "abgelehnt");
        return;
    }
    if (what == "demo") UltraMC::testPackets();
    if (what == "pak") {
        for (auto &p : UltraMC::packets()) Serial.printf("[Paket] %lu %s art=%d direkt=%d relais=%d weg=%s %d dBm %d B\n", (unsigned long)p.id, UltraDp::meshClock(p.time).c_str(),
            p.type, p.direct, p.hops, UltraDp::meshHex(p.way, p.hops * p.hashSize).c_str(), p.rssi, p.len);
        for (auto &p : UltraMC::peers(false)) Serial.printf("[Geraet] %s relais=%d weg=%s %d dBm %s\n", UltraDp::meshHex(p.key, 4).c_str(), p.hops,
            UltraDp::meshHex(p.way, p.hops == 255 ? 0 : p.hops * p.hashSize).c_str(), p.rssi, p.name);
    }
    if (what.startsWith("neu")) UltraMC::testUnread(what.substring(3).toInt());
    if (what == "bg1" || what == "bg0") Serial.printf("[MeshCore] Hintergrund %s: %d\n", what.c_str(), UltraMC::setBackground(what == "bg1"));
    if (what == "ble1" || what == "ble0") {
        const bool ok = UltraMC::setPhone(what == "ble1");
        const char *e = what == "ble1" ? UltraMC::start(true) : nullptr;
        Serial.printf("[Handy] %s gespeichert=%d %s\n", what.c_str(), ok, e ? e : "");
    }
    if (what == "pin") Serial.printf("[Handy] PIN %u\n", (unsigned)UltraMC::pin());
    Serial.printf("[Handy] %s\n", UltraMC::phoneText());
    if (UltraMC::simulating()) Serial.printf("[Sim] an, an den PC statt gesendet: %lu\n", (unsigned long)UltraMC::simulatedTx());
    const UltraMC::Stats s = UltraMC::stats();
    Serial.printf("[MeshCore] hoert=%d hintergrund=%d neu=%u\n", UltraMC::listening(), UltraMC::background(), UltraMC::unread());
    Serial.printf("[MeshCore] an=%d rx=%lu defekt=%lu tx=%lu fehler=%lu luft=%lu ms rauschen=%d stapel=%u kontakte=%d min=%lu\n", UltraMC::running(),
                  (unsigned long)s.rx, (unsigned long)s.bad, (unsigned long)s.tx, (unsigned long)s.txFail, (unsigned long)s.airMs, s.noise, s.stackFree,
                  s.contacts, (unsigned long)s.minutes);
    if (what == "nah" && UltraMC::running()) { const char *e = UltraMC::advert(false); Serial.printf("[MeshCore] Vorstellung nur an Nachbarn: %s\n", e ? e : "ok"); }
}
