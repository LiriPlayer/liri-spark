// 24.12.2026 (N3): Liri-Fernbedienung (Bluetooth-Tastatur) neu. user: «mit meinem Fire TV … zu
// verkoppeln … nachdem irgendwie koppeln war das auch nichts».
// Befunde vorher (PC als Gegenstelle nachgestellt): Name «keyboard_99» statt Liri; nach 45 s stiller
// Abbruch; «verbunden» schon vor dem Koppeln; jede kurze Trennung beendete alles und die Uhr war
// danach nicht mehr sichtbar (Android trennt beim Koppeln und verbindet neu); keine Pfeiltasten/OK,
// ohne die ein Fire TV nicht bedienbar ist.
// Jetzt: sichtbar als «Liri Watch», bleibt bereit bis user schliesst, nach Trennung sofort wieder
// sichtbar, bereit erst wenn die Gegenstelle die Tasten wirklich abonniert hat.
// Ausfall: Gegenstelle weg -> Anzeige «Warte …», Taste wird verworfen; alter Schlüssel passt nicht
// mehr -> «Neu koppeln» löscht nur die Bluetooth-Schlüssel der Uhr.
// S13 (24.12.2026): Masse und Symbole nach Codex-Abnahme S12 §5 (quer überlappten Rechts und
// Start/Pause); «Neu koppeln» fragt vor dem Löschen nach.
// S17 (24.12.2026, Einteilung von Claude, user «mach möglichst logische Einteilung … nicht, dass man
// sich konzentrieren muss, wo man drauf tippt»): zwei Bedienarten mit gleicher unterer Leiste.
//   * Touchpad (Standard): grosse Mittelfläche, Wischen ↑↓←→ = Pfeile (mit Wiederholung beim
//     Halten/Nachwischen), Tippen = OK. Kein Zielen auf kleine Knöpfe.
//   * Tasten: klassisches Steuerkreuz, grössere Flächen.
//   * Umschalter oben links (Symbol zeigt den Zielmodus), Wahl in NVS (ultra-ui/remotePad) gemerkt.
//   * Untere Leiste in beiden Modi gleich (Zurück · Start/Pause · Home) -> feste Plätze,
//     Muskelgedächtnis.
// S18 (24.12.2026, user): Leiser/Lauter entfernt (Uhr hat kein IR); Pad und Tasten sind dafür grösser.
//   * Halten/Wiederholung: Pfeile (Tasten + Wischen) wiederholen; OK/Zurück/Home/Play
//     einmal (sonst springt der Fire TV).
//   * Auto-Vordergrund: wird die Verbindung nutzbar, holt sich die Fernbedienung nach vorn.
//   * X fragt vor dem Schliessen nach («Abbrechen» vorgewählt). Hardware-Zurück beendet direkt.
// Included by ultra_pics.cpp after ultra_overlay.inc.
#include "core/ultra_activity.h"
#include "modules/badusb_ble/ducky_typer.h"
#include <BleKeyboard.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <globals.h>
extern volatile bool ultraSwipeEnabled;

namespace UltraRemote {
using UltraOv::Box;
enum Key { Up, Down, Left, Right, Ok, Back, Play, Home, Keys };
const char *const kNames[Keys] = {"Hoch", "Runter", "Links", "Rechts", "OK", "Zurück", "Start / Pause", "Home"};
constexpr int kSwipe = 34; // finger must travel this far before a swipe counts (vs. a tap = OK)

struct RLayout {
    Box b[Keys];
    Box pad; // touchpad gesture area
    Box tog; // mode toggle, top-left
};

// Same lower button row in both modes; only the centre swaps between touchpad and D-pad.
void layout(RLayout &L, int W, int H) {
    const bool wide = W > H;
    auto at = [&](int x, int y, int w, int h) { return Box{x - w / 2, y - h / 2, w, h}; };
    Box *b = L.b;
    L.tog = Box{UltraOv::kSideX, UltraOv::kTop, 56, UltraOv::kBtn};
    if (!wide) { // portrait 410 x 502
        const int cx = 205, cy = 241, d = 92, s = 90;
        b[Up] = at(cx, cy - d, s, s); b[Down] = at(cx, cy + d, s, s);
        b[Left] = at(cx - d, cy, s, s); b[Right] = at(cx + d, cy, s, s); b[Ok] = at(cx, cy, s, s);
        L.pad = Box{20, 84, 370, 314};
        b[Back] = Box{28, 408, 106, 60}; b[Play] = Box{142, 408, 126, 60}; b[Home] = Box{276, 408, 106, 60};
    } else { // landscape 502 x 410
        const int cx = 150, cy = 224, d = 92, s = 90;
        b[Up] = at(cx, cy - d, s, s); b[Down] = at(cx, cy + d, s, s);
        b[Left] = at(cx - d, cy, s, s); b[Right] = at(cx + d, cy, s, s); b[Ok] = at(cx, cy, s, s);
        L.pad = Box{18, 74, 266, 300};
        b[Back] = Box{300, 86, 92, 140}; b[Home] = Box{400, 86, 92, 140};
        b[Play] = Box{300, 238, 192, 130};
    }
}
// drawn symbols in the current ink, centred on (x, y)
void symbol(int key, float x, float y) {
    using UltraOv::line;
    auto chain = [&](std::initializer_list<UltraOv::Pt> p, float half) {
        for (auto i = p.begin(); i + 1 != p.end(); ++i) line(x + i[0].x, y + i[0].y, x + i[1].x, y + i[1].y, half);
    };
    switch (key) {
        case Up: chain({{-11, 6}, {0, -6}, {11, 6}}, 2); break;
        case Down: chain({{-11, -6}, {0, 6}, {11, -6}}, 2); break;
        case Left: chain({{6, -11}, {-6, 0}, {6, 11}}, 2); break;
        case Right: chain({{-6, -11}, {6, 0}, {-6, 11}}, 2); break;
        case Back: chain({{13, 0}, {-12, 0}}, 1.5f); chain({{-1, -11}, {-12, 0}, {-1, 11}}, 1.5f); break;
        case Home:
            chain({{-13, 0}, {0, -12}, {13, 0}}, 1.5f);
            chain({{-10, 0}, {-10, 11}, {-3, 11}, {-3, 3}, {3, 3}, {3, 11}, {10, 11}, {10, 0}}, 1.5f);
            break;
        case Play:
            UltraOv::tri(x - 10, y, 18, 22, 1);
            line(x + 7, y - 9, x + 7, y + 9, 2.5f); line(x + 16, y - 9, x + 16, y + 9, 2.5f);
            break;
    }
}
// toggle glyph in the current ink: show the mode you switch TO
void toggleIcon(const Box &b, bool toPad) {
    using UltraOv::line;
    const float cx = b.x + b.w / 2.f, cy = b.y + b.h / 2.f;
    if (toPad) { // -> touchpad: a pad outline with a swipe arrow
        line(cx - 14, cy - 11, cx + 14, cy - 11, 1.2f); line(cx - 14, cy + 11, cx + 14, cy + 11, 1.2f);
        line(cx - 14, cy - 11, cx - 14, cy + 11, 1.2f); line(cx + 14, cy - 11, cx + 14, cy + 11, 1.2f);
        line(cx - 6, cy + 6, cx + 7, cy - 7, 1.7f);
        line(cx + 7, cy - 7, cx + 1, cy - 7, 1.7f); line(cx + 7, cy - 7, cx + 7, cy - 1, 1.7f);
    } else { // -> buttons: a mini D-pad
        auto ch = [&](std::initializer_list<UltraOv::Pt> p) {
            for (auto i = p.begin(); i + 1 != p.end(); ++i) line(cx + i[0].x, cy + i[0].y, cx + i[1].x, cy + i[1].y, 1.3f);
        };
        ch({{-5, -7}, {0, -12}, {5, -7}});
        ch({{-5, 7}, {0, 12}, {5, 7}});
        ch({{-7, -5}, {-12, 0}, {-7, 5}});
        ch({{7, -5}, {12, 0}, {7, 5}});
    }
}
String shownName; // what the TV lists
void paint(const RLayout &L, const Box &again, bool padMode, bool ready, bool link, bool bonded, int pressed, int flash) {
    using namespace UltraOv;
    memset(s.px, 0, (size_t)s.W * s.H * 2);
    const auto &p = SparkUI::menu();
    const Box *b = L.b;
    drawClose(p.surface);
    auto drawKey = [&](const Box &bx, int key, bool down) {
        if (down && luminance(p.accent) < 0.1f) { // very dark accent on black: bright inner edge
            pill(bx, 0xFFFF, 255);
            pill({bx.x + 2, bx.y + 2, bx.w - 4, bx.h - 4}, p.accent, 255);
        } else pill(bx, down ? p.accent : (key == Ok ? p.active : p.surface), 255);
        Ink ink(down ? inkOn(p.accent) : 0xFFFF);
        if (key == Ok) label(bx, "OK", kFontTitle);
        else symbol(key, bx.x + bx.w / 2.f, bx.y + bx.h / 2.f);
    };
    if (ready) {
        // mode toggle, top-left
        pill(L.tog, pressed == -3 ? p.accent : p.surface, 255);
        { Ink ink(pressed == -3 ? inkOn(p.accent) : 0xFFFF); toggleIcon(L.tog, !padMode); }
        // connection word, centred so it clears toggle and X
        { Ink ink(p.text); const char *t = "Verbunden"; text(t, (s.W - textW(t)) / 2, 40); }
        if (padMode) {
            pill(L.pad, p.surface, 255);
            const int cx = L.pad.x + L.pad.w / 2, cy = L.pad.y + L.pad.h / 2, in = 32;
            const struct { int key, x, y; } hint[] = {
                {Up, cx, L.pad.y + in}, {Down, cx, L.pad.y + L.pad.h - in},
                {Left, L.pad.x + in, cy}, {Right, L.pad.x + L.pad.w - in, cy}};
            for (const auto &h : hint) { Ink ink(flash == h.key ? p.accent : p.secondary); symbol(h.key, h.x, h.y); }
            { Ink ink(flash == Ok ? p.accent : p.text); const char *o = "OK"; text(o, cx - textW(o, kFontTitle) / 2, cy, kFontTitle); }
        } else {
            for (int i = Up; i <= Ok; ++i) drawKey(b[i], i, i == pressed);
        }
        for (int i = Back; i < Keys; ++i) drawKey(b[i], i, i == pressed);
    } else {
        { Ink ink(p.text); text(link ? "Koppeln" : "Bereit", 68, 40); }
        const bool wide = s.W > s.H;
        const std::string name = UltraText::middle(UltraType::font(kFontTitle), shownName.c_str(), s.W - 80);
        const struct { const char *t; int font, high, flat; } lines[] = {
            {"Am Fernseher wählen", kFontRead, 116, 96}, {name.c_str(), kFontTitle, 156, 132},
            {"Einstellungen", kFontRead, 214, 176}, {"Controller und Bluetooth", kFontRead, 248, 206},
            {"Andere Bluetooth-Geräte", kFontRead, 282, 236}, {"Gerät hinzufügen", kFontRead, 316, 266}};
        int i = 0;
        for (const auto &l : lines) {
            Ink ink(i++ < 2 ? p.text : p.secondary);
            text(l.t, (s.W - textW(l.t, l.font)) / 2, wide ? l.flat : l.high, l.font);
        }
        if (bonded) { pill(again, p.surface, 255); Ink ink(p.text); label(again, "Neu koppeln"); }
    }
    show();
}
void send(BleKeyboard *k, int key) {
    switch (key) {
        case Up: k->press((uint8_t)KEY_UP_ARROW); break;
        case Down: k->press((uint8_t)KEY_DOWN_ARROW); break;
        case Left: k->press((uint8_t)KEY_LEFT_ARROW); break;
        case Right: k->press((uint8_t)KEY_RIGHT_ARROW); break;
        case Ok: k->press((uint8_t)KEY_RETURN); break;
        case Back: k->press(KEY_MEDIA_WWW_BACK); break;
        case Play: k->press(KEY_MEDIA_PLAY_PAUSE); break;
        case Home: k->press(KEY_MEDIA_WWW_HOME); break;
        default: return;
    }
    delay(25); // short enough for one step, long enough for slow hosts
    k->releaseAll();
    Serial.printf("[Remote] %s\n", kNames[key]);
}
static bool loadPadPref() {
    Preferences p; bool v = true;
    if (p.begin("ultra-ui", true)) { v = p.getBool("remotePad", true); p.end(); }
    return v;
}
static void savePadPref(bool v) {
    Preferences p;
    if (p.begin("ultra-ui", false)) { p.putBool("remotePad", v); p.end(); }
}
} // namespace UltraRemote

void ultraLiriRemote() {
    using namespace UltraRemote;
    HIDInterface *remote = hid_ble;
    safeCleanupDuckyBLE(remote);
    const String oldName = bruceConfigPins.bleName; // RAM only, never saved
    // «Keyboard_xx» is the factory default, not a name somebody chose
    if (oldName.isEmpty() || oldName.startsWith("Keyboard_")) bruceConfigPins.bleName = "Liri Watch";
    shownName = bruceConfigPins.bleName;
    BleKeyboard::justWorks = true;
    ducky_startKb(remote, true, 1);
    BleKeyboard::justWorks = false;
    bruceConfigPins.bleName = oldName;
    if (!remote) return;
    auto *kb = static_cast<BleKeyboard *>(remote);
    RunningActivity live(Activity::Liri);
    ultraFrameKeep(); // running session, not a submenu
    const int W = tftWidth, H = tftHeight + TOUCH_FOOTER_HEIGHT;
    if (!UltraOv::begin(W, H)) { safeCleanupDuckyBLE(remote); displayError("Speicher knapp", true); return; }
    RLayout L;
    layout(L, W, H);
    const Box again{W / 2 - 88, H - 92, 176, 56};
    std::vector<Option> snap;
    for (const char *n : kNames) snap.push_back({n, []() {}});
    inputLock();
    const bool swipe = ultraSwipeEnabled;
    ultraRawMode = true;
    EscPress = false;
    forceMenuOption = -1;
    inputUnlock();
    bool padMode = loadPadPref();
    int state = -1, pressed = -1, flash = -1, last = 0, fx = 0, fy = 0, lx = 0, ly = 0;
    int padDir = -1;
    bool padDown = false, padMoved = false;
    bool forget = false, closeReq = false, toggleReq = false;
    bool redraw = true, published = false;
    uint32_t linkSince = 0, repeatAt = 0, advAt = 0, flashUntil = 0;
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) { redraw = true; published = false; }
        const bool link = kb->isConnected(), ready = link && kb->ready();
        const uint32_t now = millis();
        if (!link) {
            linkSince = 0;
            if (now - advAt > 500) { advAt = now; if (kb->advertise()) Serial.println("[Remote] sichtbar"); }
        } else if (!linkSince) linkSince = now;
        else if (!ready && now - linkSince > 6000) { linkSince = now; kb->secure(); } // host did not start pairing itself
        const int st = ready ? 2 : (link ? 1 : 0);
        if (st != state) {
            const bool wasReady = state == 2;
            state = st;
            redraw = true;
            BLEConnected = ready;
            ultraToolStatus(ready ? "verbunden" : (link ? "koppelt" : "bereit"));
            if (st == 2 && !wasReady) ultraOverlayOpen(); // becomes usable -> bring the remote to the front
            Serial.printf("[Remote] state %d bonds=%d\n", st, NimBLEDevice::getNumBonds());
        }
        if (flash >= 0 && int32_t(now - flashUntil) >= 0) { flash = -1; redraw = true; }
        if (!(isSleeping || isScreenOff) && redraw) {
            paint(L, again, padMode, ready, link, NimBLEDevice::getNumBonds() > 0, pressed, flash);
            if (!published) { ultraPublish(snap, "Liri", 0); published = true; }
            redraw = false;
        }
        int key = -1;
        bool esc = false;
        inputLock();
        if (EscPress) esc = true;
        if (forceMenuOption >= 0) { key = forceMenuOption; forceMenuOption = -1; }
        EscPress = false; SelPress = false; NextPress = false; PrevPress = false; NextPagePress = false; PrevPagePress = false;
        AnyKeyPress = false;
        inputUnlock();
        if (esc) break;
        UltraRawEvent ev;
        while (!esc && ultraRawPop(ev)) {
            const int n = ev.n, x = ev.x[0], y = ev.y[0];
            if (n && !last) { // finger down
                fx = x; fy = y; lx = x; ly = y;
                if (UltraOv::closeHit(x, y)) { ultraHapticTick(); pressed = -2; redraw = true; }
                else if (ready && L.tog.hit(x, y, 4)) { ultraHapticTick(); pressed = -3; redraw = true; }
                else if (ready && padMode && L.pad.hit(x, y)) { padDown = true; padDir = -1; padMoved = false; repeatAt = now + 450; }
                else if (ready) {
                    const int from = padMode ? Back : Up;
                    for (int i = from; i < Keys; ++i) if (L.b[i].hit(x, y, 3)) { key = i; pressed = i; redraw = true; repeatAt = now + 450; ultraHapticTick(); break; }
                }
            } else if (n && last) { // finger moved/held
                lx = x; ly = y;
                if (padDown && ready && padMode) {
                    const int dx = x - fx, dy = y - fy;
                    if (max(abs(dx), abs(dy)) >= kSwipe) {
                        const int d = abs(dx) > abs(dy) ? (dx > 0 ? Right : Left) : (dy > 0 ? Down : Up);
                        if (d != padDir) { padDir = d; key = d; padMoved = true; flash = d; flashUntil = now + 150; repeatAt = now + 450; ultraHapticTick(); redraw = true; }
                    }
                }
            } else if (!n && last) { // finger up
                if (pressed == -2) { if (UltraOv::closeHit(lx, ly)) closeReq = true; pressed = -1; redraw = true; }
                else if (pressed == -3) { if (ready && L.tog.hit(lx, ly, 4)) toggleReq = true; pressed = -1; redraw = true; }
                else if (padDown) { if (!padMoved) { key = Ok; flash = Ok; flashUntil = now + 150; ultraHapticTick(); redraw = true; } padDown = false; padDir = -1; }
                else if (!ready && again.hit(fx, fy) && again.hit(lx, ly) && NimBLEDevice::getNumBonds() > 0) { ultraHapticTick(); forget = true; }
                else { if (pressed >= 0) redraw = true; pressed = -1; }
            }
            last = n;
        }
        if (esc) break;
        if (toggleReq) {
            toggleReq = false;
            padMode = !padMode;
            savePadPref(padMode);
            pressed = -1; flash = -1; padDown = false; padDir = -1;
            redraw = true;
            ultraHapticTick();
        }
        if (forget) { // deletes every stored pairing of the watch: ask first, «Abbrechen» preselected
            forget = false;
            inputLock(); ultraRawMode = false; inputUnlock();
            std::vector<Option> ask = {{"Abbrechen", []() {}}, {"Ja, löschen", []() {}}};
            const int a = loopOptions(ask, MENU_TYPE_REGULAR, "Alle entkoppeln?");
            if (a == 1 && !ultraStopping()) {
                NimBLEDevice::deleteAllBonds();
                Serial.println("[Remote] Schlüssel gelöscht");
            }
            inputLock();
            ultraRawMode = true;
            EscPress = false;
            forceMenuOption = -1;
            inputUnlock();
            last = 0; pressed = -1; flash = -1; padDown = false; padDir = -1;
            redraw = true; published = false;
            continue;
        }
        if (closeReq) { // the on-screen X asks before leaving; hardware back still exits at once
            closeReq = false;
            inputLock(); ultraRawMode = false; inputUnlock();
            std::vector<Option> ask = {{"Abbrechen", []() {}}, {"Schliessen", []() {}}};
            const int a = loopOptions(ask, MENU_TYPE_REGULAR, "Fernbedienung schliessen?");
            const bool leave = a == 1 && !ultraStopping();
            inputLock();
            ultraRawMode = true;
            EscPress = false;
            forceMenuOption = -1;
            inputUnlock();
            last = 0; pressed = -1; flash = -1; padDown = false; padDir = -1;
            redraw = true; published = false;
            if (leave) break;
            continue;
        }
        if (key >= 0 && key < Keys && ready) send(kb, key);
        // held: direction (pad or arrows) repeats
        if (ready) {
            if (padDown && padDir >= 0 && int32_t(now - repeatAt) >= 0) {
                send(kb, padDir); repeatAt = now + 160; flash = padDir; flashUntil = now + 150; redraw = true;
            } else if (pressed >= 0 && last && !padDown) {
                const bool rep = !padMode && pressed <= Right;
                if (rep && int32_t(now - repeatAt) >= 0) { send(kb, pressed); repeatAt = now + 160; }
            }
        }
        if (!redraw) delay(8);
    }
    inputLock();
    ultraRawMode = false;
    ultraSwipeEnabled = swipe;
    inputUnlock();
    UltraOv::end();
    ultraHideMenu();
    BLEConnected = false;
    safeCleanupDuckyBLE(remote);
}
