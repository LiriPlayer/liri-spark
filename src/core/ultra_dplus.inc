// S19 (24.12.2026, user «Go. Baue alles um wie chatgpt mit d+»): Sub-GHz nach Codex-Entwurf D+
// (vorbereitung/subghz/neu-20261224/DESIGN-Codex.md, Masse aus Menue.html). Nichts wird gesperrt oder
// begrenzt: alle bisherigen Funktionen bleiben erreichbar, alle Dateiaktionen gelten für jede Datei.
// Ausfall: kein PSRAM -> Meldung, zurück; SD fehlt -> «Erneut prüfen»; Datei kaputt -> Meldung, Liste.
// Included by ultra_sub.inc (main_menu TU), after UltraSubTx.
#include "ultra_overlay.inc"
#include "ultra_zoom.h"
#include <SD.h>
bool deleteFromSd(FS fs, String path);                        // sd_functions.cpp
void ultraRecentAdd(FS &fs, const String &path);              // sd_functions.cpp
extern String ultraMovedTo;                                   // sd_functions.cpp
void watchMoveCopy(FS &fs, const String &path, bool move);    // sd_functions.cpp
bool watchRenameFile(FS &fs, const String &path, String *newName);
bool watchDeleteFile(FS &fs, const String &path);
extern bool ultraMenuRest();
extern void ultraHapticTick();
bool ultraTransfer(FS &src, const String &path, FS &fs, const String &folder, bool move);   // sd_functions.cpp

namespace UltraDp {
using UltraOv::Box;
using UltraOv::Ink;
using UltraOv::Pt;
using UltraOv::line;
constexpr int F_TITLE = 9, F_SMALL = 10, F_SUB = 11, F_TILE = 6, F_ROW = 1, F_ACT = 12, F_FOOT = 8;
constexpr uint16_t kWhite = 0xffff, kMuted = 0xad57, kStop = 0xfcaf, kDone = 0x6f57, kDanger = 0xfc8f,
                   kStar = 0xfe6b, kDisabled = 0x2126, kDark = 0x08a3;

enum Ico { iNone, iFolder, iBack, iNext, iMore, iRec, iMeter, iCube, iWifi, iStar, iStarOn, iSend, iStop, iPlay, iInfo,
           iCopy, iDel, iEdit, iMove, iWave, iCode, iRestart, iAlert, iCheck, iExpand, iShrink, iRadio, iFile, iGear, iPower };

inline const SparkUI::Palette &pal() { return SparkUI::menu(); }
static int sw() { return tftWidth; }
static int sh() { return tftHeight + TOUCH_FOOTER_HEIGHT; }
static bool wide() { return sw() > sh(); }

// ---- strokes of the mockup icons (24 x 24 viewBox) ----
static void stroke(float cx, float cy, float k, std::initializer_list<Pt> p, float half) {
    for (auto i = p.begin(); i + 1 < p.end(); ++i)
        line(cx + (i[0].x - 12) * k, cy + (i[0].y - 12) * k, cx + (i[1].x - 12) * k, cy + (i[1].y - 12) * k, half);
}
static void ring(float cx, float cy, float k, float x, float y, float r, float half, float from = 0, float to = 6.2832f) {
    const int n = 20;
    for (int i = 0; i < n; ++i) {
        const float a = from + (to - from) * i / n, b = from + (to - from) * (i + 1) / n;
        line(cx + (x + r * cosf(a) - 12) * k, cy + (y + r * sinf(a) - 12) * k,
             cx + (x + r * cosf(b) - 12) * k, cy + (y + r * sinf(b) - 12) * k, half);
    }
}
static void icon(int id, int cx, int cy, int size, uint16_t color) {
    Ink ink(color);
    const float k = size / 24.f, h = max(0.9f, k * 0.95f);
    auto s = [&](std::initializer_list<Pt> p) { stroke(cx, cy, k, p, h); };
    auto c = [&](float x, float y, float r) { ring(cx, cy, k, x, y, r, h); };
    switch (id) {
        case iFolder: s({{2, 7}, {2, 4}, {10, 4}, {13, 7}, {22, 7}, {22, 20}, {2, 20}, {2, 7}, {9, 7}}); break;
        case iBack: s({{21, 12}, {3, 12}}); s({{11, 4}, {3, 12}, {11, 20}}); break;
        case iNext: s({{9, 5}, {16, 12}, {9, 19}}); break;
        case iMore: for (int x = 4; x <= 20; x += 8) ring(cx, cy, k, x, 12, 0.6f, h * 1.4f); break;
        case iRec: c(12, 12, 10); c(12, 12, 4); break;
        case iMeter: s({{3, 18}, {3, 9}}); s({{9, 21}, {9, 3}}); s({{15, 20}, {15, 6}}); s({{21, 17}, {21, 9}}); break;
        case iCube: s({{12, 2}, {22, 7}, {22, 17}, {12, 22}, {2, 17}, {2, 7}, {12, 2}}); s({{12, 22}, {12, 12}, {2, 7}}); s({{12, 12}, {22, 7}}); break;
        case iWifi: ring(cx, cy, k, 12, 20, 15, h, 3.93f, 5.5f); ring(cx, cy, k, 12, 20, 10, h, 3.93f, 5.5f);
            ring(cx, cy, k, 12, 20, 5, h, 3.93f, 5.5f); ring(cx, cy, k, 12, 20, 0.6f, h); break;
        case iStar: case iStarOn: {
            static const Pt star[] = {{12, 2}, {15, 8.5f}, {22, 9.3f}, {16.8f, 14}, {18.2f, 21}, {12, 17.5f},
                                      {5.8f, 21}, {7.2f, 14}, {2, 9.3f}, {9, 8.5f}};
            if (id == iStarOn) {
                Pt q[10];
                for (int i = 0; i < 10; ++i) q[i] = {cx + (star[i].x - 12) * k, cy + (star[i].y - 12) * k};
                UltraOv::poly(q, 10);
            }
            for (int i = 0; i < 10; ++i) s({star[i], star[(i + 1) % 10]});
            break;
        }
        case iSend: s({{2, 10}, {22, 2}, {14, 22}, {11, 13}, {2, 10}}); s({{11, 13}, {22, 2}}); break;
        case iStop: UltraOv::pill({cx - size / 3, cy - size / 3, size * 2 / 3, size * 2 / 3}, color, 255, 2); break;
        case iPlay: UltraOv::tri(cx, cy, size * 0.6f, size * 0.7f, 1); break;
        case iInfo: c(12, 12, 10); s({{12, 11}, {12, 17}}); s({{12, 7}, {12, 7.3f}}); break;
        case iCopy: s({{8, 8}, {21, 8}, {21, 21}, {8, 21}, {8, 8}}); s({{4, 16}, {3, 16}, {3, 3}, {16, 3}, {16, 4}}); break;
        case iDel: s({{3, 6}, {21, 6}}); s({{6, 6}, {7, 21}, {17, 21}, {18, 6}}); s({{9, 6}, {9, 3}, {15, 3}, {15, 6}});
            s({{10, 11}, {10, 16}}); s({{14, 11}, {14, 16}}); break;
        case iEdit: s({{4, 20}, {5, 15}, {16, 4}, {20, 8}, {9, 19}, {4, 20}}); s({{14, 6}, {18, 10}}); break;
        case iMove: s({{10, 20}, {2, 20}, {2, 4}, {10, 4}, {13, 7}, {22, 7}, {22, 11}}); s({{11, 16}, {22, 16}}); s({{18, 12}, {22, 16}, {18, 20}}); break;
        case iWave: s({{1, 14}, {5, 14}, {5, 6}, {9, 6}, {9, 19}, {14, 19}, {14, 4}, {18, 4}, {18, 14}, {23, 14}}); break;
        case iCode: s({{7, 6}, {2, 12}, {7, 18}}); s({{17, 6}, {22, 12}, {17, 18}}); s({{14, 4}, {10, 20}}); break;
        case iRestart: s({{3, 4}, {3, 10}, {9, 10}}); ring(cx, cy, k, 12, 12, 9, h, -2.9f, 2.9f); break;
        case iAlert: s({{12, 3}, {23, 21}, {1, 21}, {12, 3}}); s({{12, 10}, {12, 14}}); s({{12, 17}, {12, 17.3f}}); break;
        case iCheck: s({{4, 12}, {9, 17}, {20, 6}}); break;
        case iExpand: s({{9, 4}, {3, 4}, {3, 10}}); s({{3, 4}, {10, 11}}); s({{15, 20}, {21, 20}, {21, 14}}); s({{21, 20}, {14, 13}}); break;
        case iShrink: s({{3, 3}, {10, 10}}); s({{4, 10}, {10, 10}, {10, 4}}); s({{21, 21}, {14, 14}}); s({{20, 14}, {14, 14}, {14, 20}}); break;
        case iRadio: s({{12, 20}, {12, 12}}); c(12, 12, 2); ring(cx, cy, k, 12, 12, 6.5f, h, 2.4f, 3.9f); ring(cx, cy, k, 12, 12, 6.5f, h, -0.75f, 0.75f);
            ring(cx, cy, k, 12, 12, 10.5f, h, 2.4f, 3.9f); ring(cx, cy, k, 12, 12, 10.5f, h, -0.75f, 0.75f); break;
        case iFile: s({{5, 2}, {14, 2}, {19, 7}, {19, 22}, {5, 22}, {5, 2}}); s({{14, 2}, {14, 8}, {19, 8}}); s({{9, 13}, {15, 13}}); s({{9, 17}, {13, 17}}); break;
        case iPower: s({{12, 3}, {12, 11}}); ring(cx, cy, k, 12, 13, 8, h, -1.05f, 4.19f); break;
        case iGear: s({{2, 6}, {7, 6}}); c(9, 6, 2); s({{11, 6}, {22, 6}}); s({{2, 12}, {14, 12}}); c(16, 12, 2); s({{18, 12}, {22, 12}});
            s({{2, 18}, {7, 18}}); c(9, 18, 2); s({{11, 18}, {22, 18}}); break;
        default: break;
    }
}

// ---- drawing helpers ----
static void txt(const String &t, int x, int midY, int font, uint16_t color, int maxw = 0) {
    Ink ink(color);
    if (maxw > 0 && UltraOv::textW(t.c_str(), font) > maxw) {
        const std::string m = UltraText::middle(UltraType::font(font), t.c_str(), maxw);
        UltraOv::text(m.c_str(), x, midY, font);
    } else UltraOv::text(t.c_str(), x, midY, font);
}
static void centred(const String &t, int cx, int midY, int font, uint16_t color, int maxw) {
    const int w = min(UltraOv::textW(t.c_str(), font), maxw);
    txt(t, cx - w / 2, midY, font, color, maxw);
}
static void clear() { // in bands: the whole picture takes tens of ms, a signal may come (FF16)
    for (int y = 0; y < UltraOv::s.H && !UltraOv::stopped(); y += 8)
        memset(UltraOv::s.px + (size_t)y * UltraOv::s.W, 0, (size_t)UltraOv::s.W * min(8, UltraOv::s.H - y) * 2);
}
static void box(const Box &b, uint16_t color, float r = 24) { UltraOv::pill(b, color, 255, r); }
static void outline(const Box &b, uint16_t color, float r) {
    Ink ink(color);
    line(b.x + r, b.y + 1, b.x + b.w - r, b.y + 1, 1);
    line(b.x + r, b.y + b.h - 2, b.x + b.w - r, b.y + b.h - 2, 1);
    line(b.x + 1, b.y + r, b.x + 1, b.y + b.h - r, 1);
    line(b.x + b.w - 2, b.y + r, b.x + b.w - 2, b.y + b.h - r, 1);
    const float c[4][4] = {{b.x + r, b.y + r, 3.1416f, 4.7124f}, {b.x + b.w - 1 - r, b.y + r, 4.7124f, 6.2832f},
                           {b.x + b.w - 1 - r, b.y + b.h - 1 - r, 0, 1.5708f}, {b.x + r, b.y + b.h - 1 - r, 1.5708f, 3.1416f}};
    for (auto &q : c)
        for (int i = 0; i < 8; ++i) {
            const float a = q[2] + (q[3] - q[2]) * i / 8, z = q[2] + (q[3] - q[2]) * (i + 1) / 8;
            line(q[0] + (r - 1) * cosf(a), q[1] + (r - 1) * sinf(a), q[0] + (r - 1) * cosf(z), q[1] + (r - 1) * sinf(z), 1);
        }
}
static void head(const String &small, const String &title, int rightRoom = 0) {
    if (wide()) txt(title, 68, 40, F_TITLE, kWhite, sw() - 136 - rightRoom);
    else {
        txt(small, 66, 30, F_SMALL, pal().secondary, 278 - rightRoom);
        txt(title, 66, 55, F_TITLE, kWhite, 278 - rightRoom);
    }
}
// list head (A28): in portrait the counter stands at the right end of the small line, so the name keeps its room
static void listHead(const String &small, const String &title, const String &range, int rightRoom = 0) {
    if (!range.length()) { head(small, title, rightRoom); return; }
    if (wide()) { head(small, title + " \xC2\xB7 " + range, rightRoom); return; }
    const int room = 278 - rightRoom, rw = min(room / 2, UltraOv::textW(range.c_str(), F_SMALL));
    txt(small, 66, 30, F_SMALL, pal().secondary, room - rw - 12);
    txt(range, 66 + room - rw, 30, F_SMALL, pal().accent, rw);
    txt(title, 66, 55, F_TITLE, kWhite, room);
}
static Box headRight(int w) { return Box{sw() - (wide() ? 68 : 66) - w, wide() ? 16 : 22, w, 48}; }
static void headAction(const Box &b, int ico, const char *label, uint16_t iconColor) {
    const int tw = UltraOv::textW(label, F_FOOT), x = b.x + b.w - tw - 30;
    icon(ico, x + 11, b.y + b.h / 2, 22, iconColor);
    txt(label, x + 30, b.y + b.h / 2, F_FOOT, pal().accent);
}
static Box footBox(int slot, int slots) { // two targets 124 x 52, or one in the middle
    const int cy = wide() ? 374 : 460, mid = sw() / 2;
    const int cx = slots < 2 ? mid : (slot ? mid + 68 : mid - 68);
    return Box{cx - 62, cy - 26, 124, 52};
}
static void footItem(const Box &b, int ico, const char *label, bool pressed, bool off = false) {
    if (pressed) box(b, pal().active, 24);
    const int tw = UltraOv::textW(label, F_FOOT), x = b.x + (b.w - (tw + 30)) / 2;
    icon(ico, x + 11, b.y + b.h / 2, 23, off ? 0x4208 : pal().accent);
    txt(label, x + 30, b.y + b.h / 2, F_FOOT, off ? 0x6b4d : pal().text);
}

// ---- one screen: draw, wait for a tap ----
struct Hit { Box b; int id; const char *name; };
enum { Back = -1, SwipeNext = -3, SwipePrev = -4, Quit = -5, SwipeUp = -6, SwipeDown = -7, Refresh = -8 };
static std::function<bool()> chooseTick;   // set by a screen with live data: true = leave choose() with Refresh
static void rawOn(bool on) {
    inputLock();
    ultraRawMode = on;
    EscPress = false; SelPress = false; NextPress = false; PrevPress = false; NextPagePress = false; PrevPagePress = false;
    forceMenuOption = -1;
    inputUnlock();
    if (on) { UltraRawEvent e; while (ultraRawPop(e)) {} }
}
struct RawScope { RawScope() { rawOn(true); } ~RawScope() { rawOn(false); } };
static bool open() {
    if (UltraOv::begin(sw(), sh())) return true;
    displayError("Speicher knapp", true);
    return false;
}
static bool asleep() { return isSleeping || isScreenOff; }
static uint32_t heldMs = 0;   // how long the finger was on the last choice (0 = key or USB)
static volatile int stage = 0;                       // 1 targets 2 clear 3 draw 4 copy 5 publish, for the log
static volatile bool composing = false;             // FF16: the picture is calculated right now
static uint32_t composeUs = 0, showUs = 0, drawStops = 0;   // last picture; pictures given up
static int swipeDy = 0;       // last vertical swipe in pixels (scrolling lists, A28)
static int tapY = 0;          // y of the last tap (position bar)
// vswipe = report up/down swipes (only the scrolling lists want them; a panel must not treat them as «back»)
static int choose(const char *title, const std::function<void(int)> &draw, const std::function<std::vector<Hit>()> &make,
                  bool vswipe = false,
                  const std::function<void(int,bool)> &repeatKey = nullptr) {
    if (!open()) return Quit;
    RawScope raw;
    std::vector<Hit> hits;
    int pressed = -100, last = 0, fx = 0, fy = 0, lx = 0, ly = 0;
    uint32_t downAt = 0;
    heldMs = 0;
    bool redraw = true, orphan = false;
    int repeating = -1;
    auto stopRepeat = [&]() {
        if (repeating >= 0) { repeatKey(repeating, false); repeating = -1; pressed = -100; redraw = true; }
    };
    struct Release { decltype(stopRepeat) &stop; ~Release() { stop(); } } release{stopRepeat};
    while (!ultraStopping() && !returnToMenu) {
        if (asleep()) stopRepeat();
        if (ultraShowAlarm() || ultraMenuRest()) { stopRepeat(); redraw = true; }
        if (redraw && !asleep()) {
            stage = 1;
            open();
            hits = make();
            std::vector<Option> rows;   // USB tests see the targets as a menu
            for (auto &h : hits) rows.push_back({h.name, []() {}});
            const int64_t from = esp_timer_get_time();
            composing = true;
            stage = 2;
            clear();
            stage = 3;
            draw(pressed);
            stage = 4;
            const int64_t mid = esp_timer_get_time();
            if (!UltraOv::stopped()) UltraOv::show();
            composing = false;
            stage = 5;
            if (UltraOv::stopped()) { // FF16: a signal came: first that (chooseTick), then the picture from the start
                ++drawStops;
                if (last) delay(8);
            } else {
                composeUs = uint32_t(mid - from); showUs = uint32_t(esp_timer_get_time() - mid);
                ultraPublish(rows, title, 0); // releases the panel hold: only after drawing (G1, blue flash)
                redraw = false;
            }
            stage = 0;
        }
        if (!last && !asleep() && chooseTick && chooseTick()) return Refresh;
        inputLock();
        const bool esc = EscPress;
        const int forced = forceMenuOption;
        forceMenuOption = -1;
        EscPress = false; SelPress = false; NextPress = false; PrevPress = false; NextPagePress = false; PrevPagePress = false;
        AnyKeyPress = false;
        inputUnlock();
        if (esc) return Back;
        if (forced >= 0 && forced < (int)hits.size()) return hits[forced].id;
        UltraRawEvent ev;
        while (ultraRawPop(ev)) {
            const int n = ev.n;
            // MC4: the finger came down before this screen was built (its first point was dropped by RawScope).
            // The rest of that swipe must not count as a tap: ignore it until the finger is up.
            if (n && !last && ev.move) orphan = true;
            if (orphan) { if (!n) orphan = false; continue; }
            if (n) { lx = ev.x[0]; ly = ev.y[0]; }
            if (n && !last) {
                fx = lx; fy = ly; downAt = millis();
                for (auto &h : hits) if (h.b.hit(fx, fy, 3)) { pressed = h.id; redraw = true; ultraHapticTick(); break; }
            } else if (n && pressed != -100 && max(abs(lx - fx), abs(ly - fy)) > 24) { stopRepeat(); pressed = -100; redraw = true; }
            else if (!n && last) {
                stopRepeat();
                if (abs(lx - fx) > 60 && abs(lx - fx) > 2 * abs(ly - fy)) return lx < fx ? SwipeNext : SwipePrev;
                if (vswipe && abs(ly - fy) > 40 && abs(ly - fy) > 2 * abs(lx - fx)) { swipeDy = ly - fy; return ly < fy ? SwipeUp : SwipeDown; }
                if (pressed != -100) for (auto &h : hits) if (h.id == pressed && h.b.hit(lx, ly, 8)) { heldMs = millis() - downAt; tapY = ly; return pressed; }
                pressed = -100; redraw = true;
            }
            last = n;
        }
        if (repeatKey && last && pressed >= 0 && pressed < 48 && repeating < 0 &&
            millis() - downAt >= 420 && !asleep() && !ultraStopping() && !returnToMenu) {
            repeating = pressed;
            repeatKey(repeating, true);
        }
        if (!redraw || asleep()) delay(8);
    }
    return Quit;
}

// ---- note panel (design .note): title, name, hint lines, one wide button. 0 back, 1 button, 2 «Mehr» ----
static int panel(const String &small, const String &title, int ico, const String &name, const String &hint,
                 const char *button, int buttonIco, bool danger, bool more = false) {
    const Box p = wide() ? Box{30, 75, sw() - 60, 260} : Box{30, 89, sw() - 60, 329};
    std::vector<String> lines;
    for (int a = 0; a <= (int)hint.length();) {
        int b = hint.indexOf('\n', a);
        if (b < 0) b = hint.length();
        if (hint.length()) lines.push_back(hint.substring(a, b));
        a = b + 1;
    }
    const int line = wide() || lines.size() > 5 ? 22 : 25;
    const int total = (ico ? 56 : 0) + (name.length() ? 36 : 0) + (int)lines.size() * line + (button ? 68 : 0);
    const int top = p.y + max(6, (p.h - total) / 2);
    const Box go{p.x + 22, top + total - 54, p.w - 44, 54};
    const int a = choose(title.c_str(), [&](int pressed) {
        head(small, title);
        box(p, pal().surface, 27);
        int y = top;
        if (ico) { icon(ico, sw() / 2, y + 24, 47, pal().accent); y += 56; }
        if (name.length()) { centred(name, sw() / 2, y + 16, F_TILE, kWhite, p.w - 30); y += 36; }
        for (auto &l : lines) { centred(l, sw() / 2, y + line / 2, F_SUB, 0xce59, p.w - 30); y += line; }
        if (button) {
            box(go, danger ? kStop : pal().accent, 19);
            if (pressed == 1) outline(go, kWhite, 19);
            const int tw = UltraOv::textW(button, F_TILE), x = (sw() - tw - 34) / 2;
            icon(buttonIco, x + 11, go.y + go.h / 2, 24, kDark);
            txt(button, x + 34, go.y + go.h / 2, F_TILE, kDark);
        }
        footItem(footBox(0, more ? 2 : 1), iBack, "Zur\xC3\xBC" "ck", pressed == 0);
        if (more) footItem(footBox(1, 2), iMore, "Mehr", pressed == 2);
    }, [&]() {
        std::vector<Hit> h = {{footBox(0, more ? 2 : 1), 0, "Zur\xC3\xBC" "ck"}};
        if (button) h.push_back({go, 1, button});
        if (more) h.push_back({footBox(1, 2), 2, "Mehr"});
        return h;
    });
    return a == 1 || a == 2 || a == Refresh ? a : 0;
}
// panel without a button that may end with Refresh
static int panelLive(const String &small, const String &title, int ico, const String &name, const String &hint) {
    const int a = panel(small, title, ico, name, hint, nullptr, 0, false);
    chooseTick = nullptr;
    return a;
}
struct Row { int ico; String title, sub; uint16_t color; int right = 0; uint32_t no = 0; bool fresh = false; };   // no, fresh: hits of the Frequenzfinder
// A28 (user 28.12. «Weg A und C gefällt mir. Go»): senkrecht scrollen statt blättern (A) + mehr Zeilen und
// Sprungmarken A-Z (C). Hochformat 5 Zeilen à 62 px (Zeilenmass aus dem Querformat, gleiche Fläche wie
// vorher 4 à 80 px), quer unverändert 4. Zeilenzahl/Mass stehen hier an einer Stelle (Gestaltung: Codex).
static int listPerPage() { return wide() ? 4 : 5; }
static int listPitch() { return wide() ? 68 : 67; }
static int listTop0() { return wide() ? 72 : 80; }
static int scrollStep() { return max(1, (abs(swipeDy) + listPitch() / 2) / listPitch()); }   // Schwung: der Inhalt folgt dem Finger
static Box listRow(int i, bool bar = false) { return Box{24, listTop0() + i * listPitch(), sw() - 48 - (bar ? 22 : 0), 62}; }
// position bar on the right: track over the rows, thumb = visible part, a tap on it jumps
static Box listBar() { return Box{sw() - 38, listTop0(), 16, (listPerPage() - 1) * listPitch() + 62}; }
static int barThumb(int count, int n) { const Box t = listBar(); return constrain(t.h * count / max(1, n), 28, t.h); }
static void drawListBar(int top, int count, int n) {
    const Box t = listBar();
    const int th = barThumb(count, n), span = max(1, t.h - th);
    box(Box{t.x + 5, t.y, 6, t.h}, pal().edge, 3);
    box(Box{t.x + 5, t.y + span * min(top, max(1, n - count)) / max(1, n - count), 6, th}, pal().secondary, 3);
}
static int barTarget(int y, int count, int n) {   // tap height -> first visible row
    const Box t = listBar();
    const int span = max(1, t.h - barThumb(count, n));
    return constrain(((y - t.y - barThumb(count, n) / 2) * (n - count) + span / 2) / span, 0, max(0, n - count));
}
static char listInitial(const String &s) {
    char c = s.length() ? s[0] : '#';
    if (c >= 'a' && c <= 'z') c = char(c - 32);
    if (c >= '0' && c <= '9') return '0';
    return (c >= 'A' && c <= 'Z') ? c : '#';
}
static void drawRow(const Box &b, int ico, uint16_t iconColor, const String &title, const String &sub, bool focus, int right = iNext) {
    box(b, focus ? pal().active : pal().surface, 20);
    if (focus) outline(b, pal().accent, 20);
    const int cy = b.y + b.h / 2;
    icon(ico, b.x + 31, cy, 26, iconColor);
    if (sub.length()) {
        txt(title, b.x + 60, cy - 12, F_ROW, kWhite, b.w - 100);
        txt(sub, b.x + 60, cy + 15, F_SUB, pal().secondary, b.w - 100);
    } else txt(title, b.x + 60, cy, F_ROW, kWhite, b.w - 100);
    icon(right, b.x + b.w - 24, cy, 19, kMuted);
}
// Sprungmarken A-Z (Weg C): only the initials that really occur. Returns the row to jump to, or -1.
static int jumpScreen(const String &small, int n, const std::function<String(int)> &name) {
    std::vector<std::pair<char, int>> marks;
    for (int i = 0; i < n; ++i) {
        const char c = listInitial(name(i));
        bool have = false;
        for (auto &m : marks) have |= m.first == c;
        if (!have) marks.push_back(std::make_pair(c, i));
    }
    std::sort(marks.begin(), marks.end(),
              [](const std::pair<char, int> &a, const std::pair<char, int> &b) { return a.first < b.first; });
    std::vector<String> labels;
    labels.reserve(marks.size());
    for (auto &m : marks) labels.push_back(m.first == '0' ? String("0-9") : String(m.first));
    const int cols = wide() ? 7 : 5, gap = 6, bh = wide() ? 58 : 49;
    const int bw = (sw() - 48 - gap * (cols - 1)) / cols;
    auto cell = [&](int i) {
        const int used = min(cols, (int)marks.size() - i / cols * cols);
        const int left = (sw() - used * (bw + gap) + gap) / 2;
        return Box{left + (i % cols) * (bw + gap), listTop0() + 4 + (i / cols) * (bh + gap), bw, bh};
    };
    const int a = choose("Sprungmarke", [&](int pressed) {
        head(small, "Sprungmarke");
        for (int i = 0; i < (int)marks.size(); ++i) {
            const Box b = cell(i);
            box(b, pressed == i ? pal().active : pal().surface, 16);
            if (pressed == i) outline(b, pal().accent, 16);
            centred(labels[i], b.x + b.w / 2, b.y + b.h / 2, F_TILE, pal().text, b.w - 8);
        }
        footItem(footBox(0, 1), iBack, "Zur\xC3\xBC" "ck", pressed == 100);
    }, [&]() {
        std::vector<Hit> h;
        for (int i = 0; i < (int)marks.size(); ++i) h.push_back({cell(i), i, labels[i].c_str()});
        h.push_back({footBox(0, 1), 100, "Zur\xC3\xBC" "ck"});
        return h;
    });
    return a >= 0 && a < (int)marks.size() ? marks[a].second : -1;
}
constexpr int kListRefresh = -3;   // chooseTick fired: build the rows again, the list keeps its position
static int listKeepTop = -1;
// scrolling rows (A28). -1 back, -2 «Favoriten», else the row index
static int listScreen(const String &small, const String &title, const std::vector<Row> &rows, int focus, bool favHeader = false, int *position = nullptr) {
    const int n = (int)rows.size();
    int top = position ? *position : listKeepTop >= 0 ? listKeepTop : focus >= 0 ? focus - listPerPage() / 2 : 0;
    listKeepTop = -1;
    for (;;) {
        const int per = listPerPage();
        top = constrain(top, 0, max(0, n - per));
        if (position) *position = top;
        const int count = min(per, n - top);
        const bool finder=title=="Frequenzfinder", listening=title=="Suche läuft";
        const bool scroll = n > per, jump = !finder && !listening && n > per * 3;
        const Box fav = headRight(140);
        const int slots = scroll ? 2 : 1;
        const char *next = jump ? "A-Z" : top + per >= n ? "Anfang" : "Weiter";
        const String range = scroll ? String(top + 1) + "-" + String(top + count) + " von " + String(n) : String();
        const int a = choose(title.c_str(), [&](int pressed) {
            if(listening || (finder && wide() && !top && small!="Sub-GHz")){
                head("",title,wide()?150:0);
                txt(small,sw()-210,wide()?40:30,F_SMALL,pal().secondary,150);
            } else listHead(small, title, range, favHeader ? 140 : 0);
            if(listening && n==1){
                icon(iRadio,sw()/2,sh()/2-44,50,pal().accent);
                centred(rows[0].sub,sw()/2,sh()/2+8,F_TILE,kWhite,sw()-58);
                centred("Noch kein Treffer",sw()/2,sh()/2+46,F_SUB,kMuted,sw()-58);
                drawRow(listRow(per-1,false),iRec,pal().accent,"Automatische Aufnahme","",false,iNone);
            }
            if (favHeader) headAction(fav, iStarOn, "Favoriten", kStar);
            for (int i = 0; i < count; ++i) {
                const Row &r = rows[top + i];
                if(listening && n==1)continue;
                if(listening && top+i>0){
                    Box b=listRow(i,scroll);
                    box(b,pressed==i?pal().active:pal().surface,20);
                    // FF17: number of the hit; filled = came while the screen was off and is new
                    const Box nr{b.x+10,b.y+15,r.no>99?40:32,32};
                    box(nr,r.fresh?pal().accent:pal().active,10);
                    centred(String((unsigned long)r.no),nr.x+nr.w/2,nr.y+16,F_SUB,r.fresh?kDark:kWhite,nr.w);
                    const int tx=nr.x+nr.w+10,tw=b.x+b.w-28-tx;
                    txt(r.title,tx,b.y+18,F_SUB,kWhite,tw);
                    txt(r.sub,tx,b.y+44,F_SMALL,pal().secondary,tw);
                    if(!r.right)icon(iNext,b.x+b.w-18,b.y+31,18,kMuted);
                    continue;
                }
                if(finder && (r.right==99 || r.ico==iPlay)){
                    Box b=listRow(i,scroll);
                    bool go=r.ico==iPlay, on=r.ico==iCheck, bright=go && r.sub!="Nichts angekreuzt";
                    box(b,bright?pal().accent:on?pal().active:pal().surface,20);
                    int y=b.y+b.h/2;
                    Box check={b.x+17,y-13,26,26};
                    if(go)icon(iPlay,b.x+30,y,26,bright?kDark:kMuted);
                    else if(on){box(check,pal().accent,6);icon(iCheck,b.x+30,y,22,kDark);}
                    else outline(check,kMuted,6);
                    if(pressed==i)outline(b,kWhite,20);
                    txt(r.title,b.x+56,y-12,F_ROW,bright?kDark:kWhite,b.w-65);
                    txt(r.sub,b.x+56,y+15,F_SUB,bright?kDark:kMuted,b.w-65);
                    continue;
                }
                drawRow(listRow(i, scroll), r.ico, r.color ? r.color : pal().accent, r.title, r.sub, pressed == i || top + i == focus, r.right ? r.right : iNext);
            }
            if (scroll) drawListBar(top, count, n);
            if (!count) {
                icon(iFolder, sw() / 2, sh() / 2 - 45, 47, pal().accent);
                centred(title=="Favoriten"?"Noch keine Favoriten":"Keine Dateien", sw() / 2, sh() / 2 + 10, F_TILE, kWhite, sw() - 60);
            }
            footItem(footBox(0, slots), iBack, "Zur\xC3\xBC" "ck", pressed == 10);
            if (scroll) footItem(footBox(1, 2), jump ? iMore : iNext, next, pressed == 11);
        }, [&]() {
            std::vector<Hit> h;
            for (int i = 0; i < count && !(listening && n==1); ++i) h.push_back({listRow(i, scroll), i, rows[top + i].title.c_str()});
            h.push_back({footBox(0, slots), 10, "Zur\xC3\xBC" "ck"});
            if (scroll) { h.push_back({footBox(1, 2), 11, next}); h.push_back({listBar(), 13, "Position"}); }
            if (favHeader) h.push_back({fav, 12, "Favoriten"});
            return h;
        }, scroll);
        if (a == Refresh) { listKeepTop = top; return kListRefresh; }
        if (a == Back || a == 10 || a == Quit) return -1;
        if (a == 12) return -2;
        if (a == 11) {
            if (!jump) top = top + per >= n ? 0 : top + per;
            else { const int to = jumpScreen(small, n, [&](int i) { return rows[i].title; }); if (to >= 0) top = to; }
        } else if (a == 13) top = barTarget(tapY, count, n);
        else if (a == SwipeUp || a == SwipeNext) top += a == SwipeUp ? scrollStep() : per;
        else if (a == SwipeDown || a == SwipePrev) top -= a == SwipeDown ? scrollStep() : per;
        else if (a >= 0 && a < count) return top + a;
    }
}

// ---- favourites and last position (SD /LiriDPlus, no limit) ----
static std::vector<String> favs() {
    std::vector<String> v;
    File f = SD.open("/LiriDPlus/favoriten.txt", FILE_READ);
    while (f && f.available()) {
        String l = f.readStringUntil('\n');
        l.trim();
        if (l.length()) v.push_back(l);
    }
    if (f) f.close();
    return v;
}
static void saveFavs(const std::vector<String> &v) {
    if (!SD.exists("/LiriDPlus")) SD.mkdir("/LiriDPlus");
    File f = SD.open("/LiriDPlus/favoriten.txt", FILE_WRITE);
    if (!f) { displayError("SD Schreibfehler", true); return; }
    for (auto &p : v) f.println(p);
    f.close();
}
static bool isFav(const String &p) {
    for (auto &x : favs()) if (x == p) return true;
    return false;
}
static void setFav(const String &p, bool on, const String &renamed = String()) {
    auto v = favs();
    for (size_t i = v.size(); i-- > 0;) if (v[i] == p) v.erase(v.begin() + i);
    if (on) v.push_back(renamed.length() ? renamed : p);
    saveFavs(v);
}
struct Last { String path; uint64_t pos = 0, view = 0, span = 0; size_t size = 0; };
static Last lastRead() {
    Last l;
    if (!SD.exists("/LiriDPlus/zuletzt.txt")) return l;
    File f = SD.open("/LiriDPlus/zuletzt.txt", FILE_READ);
    if (!f) return l;
    l.path = f.readStringUntil('\n'); l.path.trim();
    l.pos = strtoull(f.readStringUntil('\n').c_str(), nullptr, 10);
    l.view = strtoull(f.readStringUntil('\n').c_str(), nullptr, 10);
    l.span = strtoull(f.readStringUntil('\n').c_str(), nullptr, 10);
    l.size = strtoull(f.readStringUntil('\n').c_str(), nullptr, 10);
    f.close();
    return l;
}
static void lastWrite(const Last &l) {
    if (!SD.exists("/LiriDPlus")) SD.mkdir("/LiriDPlus");
    File f = SD.open("/LiriDPlus/zuletzt.txt", FILE_WRITE);
    if (!f) return;
    f.printf("%s\n%llu\n%llu\n%llu\n%u\n", l.path.c_str(), l.pos, l.view, l.span, unsigned(l.size));
    f.close();
}

static String leaf(const String &p) { return p.substring(p.lastIndexOf('/') + 1); }
static String clockText(uint64_t us, bool tenth = true) {
    char b[24];
    const uint32_t t = uint32_t(us / 100000);
    if (tenth) snprintf(b, sizeof b, "%lu:%02lu,%lu", (unsigned long)(t / 600), (unsigned long)(t / 10 % 60), (unsigned long)(t % 10));
    else snprintf(b, sizeof b, "%lu:%02lu", (unsigned long)(t / 600), (unsigned long)(t / 10 % 60));
    return b;
}
static String secText(uint64_t us, uint64_t span) {
    char b[24];
    if (span < 1000000) snprintf(b, sizeof b, "%lu,%03lu", (unsigned long)(us / 1000000), (unsigned long)(us % 1000000 / 1000));
    else snprintf(b, sizeof b, "%lu,%lu", (unsigned long)(us / 1000000), (unsigned long)(us % 1000000 / 100000));
    return b;
}

// ---- signal data for the view ----
struct Signal {
    // S20f: the pulses stay in the send plan (no second copy); the time table holds every 32nd start.
    // Before: file + 2 plans + 8 bytes per pulse = about 7 MB for a 1.5 MB file -> «Keine Vorschau».
    const int32_t *seg = nullptr;   // >0 carrier on, <0 off (µs), owned by UltraSubTx::Loaded
    uint64_t *mark = nullptr;       // start of segment 0, 32, 64 ...
    size_t n = 0;
    uint64_t sum = 0;
    static constexpr size_t kStep = 32;
    static constexpr int cols = 99;
    uint8_t over[cols] = {};        // share «on» of the whole file
    mutable uint8_t dense[128] = {};   // last dense view, so a running send does not add it up again
    mutable uint64_t denseView = UINT64_MAX, denseSpan = 0;
    struct Walk { size_t i = 0; uint64_t t = 0; };   // segment and its start
    Signal() = default;
    Signal(const Signal &) = delete;
    Signal &operator=(const Signal &) = delete;
    ~Signal() { free(mark); }
    uint32_t len(size_t i) const { return uint32_t(seg[i] > 0 ? seg[i] : -seg[i]); }
    uint64_t total() const { return sum; }
    uint64_t at(size_t i) const {
        if (i >= n) return sum;
        uint64_t t = mark[i / kStep];
        for (size_t k = i / kStep * kStep; k < i; ++k) t += len(k);
        return t;
    }
    Walk walk(uint64_t t) const {   // segment containing t (the last one at the end)
        if (!n) return {};
        size_t lo = 0, hi = (n + kStep - 1) / kStep;
        while (lo + 1 < hi) { const size_t m = (lo + hi) / 2; if (mark[m] <= t) lo = m; else hi = m; }
        Walk w{lo * kStep, mark[lo]};
        while (w.i + 1 < n && w.t + len(w.i) <= t) w.t += len(w.i++);
        return w;
    }
    size_t find(uint64_t t) const { return walk(t).i; }
    // share of «on» time in [a, b); w = running start segment
    float share(uint64_t a, uint64_t b, Walk &w) const {
        uint64_t on = 0;
        while (w.i < n && w.t + len(w.i) <= a) w.t += len(w.i++);
        Walk k = w;
        while (k.i < n && k.t < b) {
            const uint64_t e = k.t + len(k.i);
            if (seg[k.i] > 0) on += min(b, e) - max(a, k.t);
            k.t = e; ++k.i;
        }
        return b > a ? float(on) / float(b - a) : 0;
    }
    uint64_t firstSpan() const { // about as many edges as in the design, at most 8 s
        return n ? max<uint64_t>(min<uint64_t>(min<uint64_t>(sum, 8000000), at(min<size_t>(n, 44))), 1) : 1;
    }
    bool take(const int32_t *p, size_t count) {
        if (!p || !count) return false;
        mark = (uint64_t *)heap_caps_malloc((count + kStep - 1) / kStep * sizeof(uint64_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!mark) return false;
        seg = p; n = count;
        for (size_t k = 0; k < n; ++k) { if (k % kStep == 0) mark[k / kStep] = sum; sum += len(k); }
        Walk w;
        for (int c = 0; c < cols; ++c) over[c] = uint8_t(255 * share(sum * c / cols, sum * (c + 1) / cols, w));
        return true;
    }
};

enum State { Ready, Marked, Live, Halt, Done };
struct View {
    String name;
    uint32_t hz = 0;
    const Signal *sig = nullptr;
    const char *why = nullptr;   // nullptr = can be sent
    uint64_t pos = 0, origin = 0, view = 0, span = 1;
    State state = Ready;
    bool follow = true;
    String note;                 // last radio message
};
// 25.12.2026 (E8): the range button steps whole -> 1/2 -> 1/4 -> 1/8 -> 1/16 -> detail -> whole (ultra_zoom.h)
static uint64_t minSpanOf(const Signal &s) { return min<uint64_t>(2000, max<uint64_t>(s.total(), 1)); }
static uint64_t nextSpan(const View &v) { return ultraZoomNext(v.span, v.sig->total(), minSpanOf(*v.sig), v.sig->firstSpan()); }
struct WavGeom { Box wave, detail, bar, time, go, range, zero; };
// design: the overview bar only for long files or a zoomed view
static bool hasBar(const View &v) { return v.sig->total() > 8000000 || v.span < v.sig->total(); }
static WavGeom geom() {
    WavGeom g;
    if (!wide()) {
        g.wave = {24, 119, 362, 150}; g.detail = {24, 119, 362, 102}; g.bar = {36, 221, 338, 44};
        g.time = {30, 269, 350, 55}; g.go = {45, 334, 320, 80};
    } else {
        g.wave = {24, 104, 454, 104}; g.detail = {24, 104, 454, 56}; g.bar = {36, 160, 430, 44};
        g.time = {30, 208, 442, 44}; g.go = {70, 253, 362, 68};
    }
    g.zero = {g.time.x, g.time.y, 100, g.time.h};
    g.range = {sw() / 2 - 85, g.time.y + g.time.h / 2 - 24, 170, 48};
    return g;
}
// Panel like plot() of the design (Menue.html): grid 32 x 26, square line 2.6 px over the whole panel
// width, cursor with arrow head, overview bars below.
static void rect(int x, int y, int w, int h, uint16_t color, int alpha = 255) {
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) UltraOv::put(x + i, y + j, color, alpha);
}
static void drawPanel(const Box &d, int dh) {
    box(d, pal().surface, 22);
    for (int x = 0; x < d.w; x += 32) rect(d.x + x, d.y, 1, dh, pal().secondary, 46);
    for (int y = 26; y < dh; y += 26) rect(d.x, d.y + y, d.w, 1, pal().secondary, 46);
}
// overview of the whole file with the visible part as lens
static void drawOverview(const Box &o, const uint8_t *over, uint64_t view, uint64_t span, uint64_t total, uint64_t pos) {
    total = max<uint64_t>(total, 1);
    for (int c = 0; c < Signal::cols; ++c) {
        const int h = int(over[c] * (o.h * 0.68f) / 255 + 0.5f);
        if (h > 0) rect(o.x + c * o.w / Signal::cols, o.y + o.h * 84 / 100 - h, 2, h, pal().secondary, 210);
    }
    const int lx = o.x + int(view * o.w / total), lw = max(6, int(span * o.w / total));
    const Box lens{lx, o.y + 3, min(lw, o.x + o.w - lx), o.h - 6};
    const int lr = max(2, min(lens.w / 3, 6));
    UltraOv::pill(lens, pal().accent, 71, lr);
    outline(lens, pal().accent, lr);
    rect(o.x + int(pos * (o.w - 2) / total), o.y + 4, 2, o.h - 8, kWhite);
}
static void drawCursor(const Box &d, int dh, int x) {
    const int cx = constrain(x, d.x + 3, d.x + d.w - 3);
    rect(cx - 1, d.y + 5, 3, dh - 10, kWhite);
    Ink ink(kWhite);
    const Pt tip[] = {{cx - 6.f, d.y + 5.f}, {cx + 6.f, d.y + 5.f}, {float(cx), d.y + 13.f}};
    UltraOv::poly(tip, 3);
}
// edges closer than 4 px: show the share «on» per column («Anteil ein»)
static bool isDense(const View &v) {
    return v.sig->n && v.sig->find(v.view + v.span) - v.sig->find(v.view) > size_t(geom().wave.w / 4);
}
static void drawWave(const View &v) {
    const WavGeom g = geom();
    const Signal &s = *v.sig;
    const Box &d = g.wave;
    if (!s.n) { box(d, pal().surface, 22); centred("Keine Vorschau", sw() / 2, d.y + d.h / 2, F_TILE, kMuted, d.w - 30); return; }
    const bool big = hasBar(v);
    const int w = d.w, dh = d.h - (big ? 46 : 0);
    drawPanel(d, dh);
    const float hi = d.y + dh * 0.24f, lo = d.y + dh * 0.76f;
    const bool inView = v.pos >= v.view && v.pos <= v.view + v.span;
    const int cursorX = inView ? d.x + int((v.pos - v.view) * w / v.span) : -1;
    const int fromX = v.origin > v.view ? d.x + int(min<uint64_t>(v.origin - v.view, v.span) * w / v.span) : d.x;
    auto colour = [&](int x) { return v.state == Live && cursorX >= 0 && x >= fromX && x < cursorX ? pal().secondary : pal().accent; };
    if (isDense(v)) {
        const int count = min<int>(w / 4, sizeof s.dense);
        if (s.denseView != v.view || s.denseSpan != v.span) {
            Signal::Walk k = s.walk(v.view);
            for (int c = 0; c < count; ++c)
                s.dense[c] = uint8_t(255 * s.share(v.view + v.span * c / count, v.view + v.span * (c + 1) / count, k) + 0.5f);
            s.denseView = v.view; s.denseSpan = v.span;
        }
        const int base = d.y + dh * 84 / 100;
        for (int c = 0; c < count; ++c) {
            const int h = int(s.dense[c] * (dh * 0.68f) / 255), x = d.x + c * 4;
            if (h > 0) rect(x + 1, base - h, 3, h, colour(x));
            rect(x, base, c + 1 == count ? w - c * 4 : 4, 2, colour(x));   // pauses stay visible as a line
        }
    } else {
        float prevY = -1;
        for (Signal::Walk k = s.walk(v.view); k.i < s.n && k.t < v.view + v.span; k.t += s.len(k.i), ++k.i) {
            const uint64_t a = max(k.t, v.view), b = min(k.t + s.len(k.i), v.view + v.span);
            if (b <= a) continue;
            const float ax = d.x + float(a - v.view) * w / v.span, bx = d.x + float(b - v.view) * w / v.span;
            const float y = s.seg[k.i] > 0 ? hi : lo;
            Ink ink(colour(int(ax)));
            if (prevY >= 0 && prevY != y) line(ax, prevY, ax, y, 1.3f);
            line(ax, y, bx, y, 1.3f);
            prevY = y;
        }
    }
    if (big) drawOverview(g.bar, s.over, v.view, v.span, s.total(), v.pos);
    if (cursorX >= 0) drawCursor(d, dh, cursorX);
}
static void drawRange(const Box &b, const String &label, bool closer, bool pressed) {   // closer: the next tap zooms in
    box(b, pressed ? pal().active : pal().surface, 14);
    const int rw = min(UltraOv::textW(label.c_str(), F_SMALL), b.w - 30), x = b.x + (b.w - rw - 22) / 2, ty = b.y + b.h / 2;
    icon(closer ? iShrink : iExpand, x + 8, ty, 16, pal().accent);
    txt(label, x + 22, ty, F_SMALL, pal().accent, b.w - 30);
}
static void drawFile(const View &v, int pressed) {
    const WavGeom g = geom();
    const int W = sw();
    const bool live = v.state == Live;
    head(isDense(v) ? "Sub-GHz \xC2\xB7 Anteil ein" : "Sub-GHz \xC2\xB7 Impulse", v.name);
    char mhz[24];
    snprintf(mhz, sizeof mhz, "%lu,%03lu MHz", (unsigned long)(v.hz / 1000000), (unsigned long)(v.hz % 1000000 / 1000));
    const int my = wide() ? 82 : 93;
    txt(mhz, wide() ? 32 : 28, my, F_FOOT, kWhite);
    const char *status = v.why ? v.why : live ? "Sendet" : v.state == Done ? "Gesendet" : v.state == Halt ? "Gestoppt"
                         : v.state == Marked ? "Startpunkt" : "Bereit";
    if (v.note.length()) status = v.note.c_str();
    const uint16_t sc = v.why || v.note.length() || live ? kStop : v.state == Done ? kDone : pal().secondary;
    const int stw = min(UltraOv::textW(status, F_SUB), 210), sx = W - (wide() ? 32 : 28) - stw;
    icon(v.why ? iInfo : live ? iRadio : v.state == Done ? iCheck : v.state == Halt ? iStop : iWave, sx - 17, my, 19, sc);
    txt(status, sx, my, F_SUB, sc, 210);
    drawWave(v);
    const uint64_t total = v.sig->total();
    const int ty = g.time.y + g.time.h / 2;
    const bool brief = total < 60000000, canZero = !live && v.pos && !v.why;
    auto seconds = [](uint64_t us) {
        char b[24];
        snprintf(b, sizeof b, "%lu,%lu", (unsigned long)(us / 1000000), (unsigned long)(us % 1000000 / 100000));
        return String(b);
    };
    auto stamp = [&](uint64_t us) {
        if (v.span < 1000000) return secText(us, v.span);
        if (brief) return seconds(us);
        return v.span < 10000000 ? clockText(us) : clockText(us, false);
    };
    if (canZero) icon(iRestart, g.time.x + 9, ty, 19, pal().accent);
    txt(brief ? seconds(v.pos) + " s" : clockText(v.pos), g.time.x + (canZero ? 24 : 0), ty, F_ROW, pal().accent);
    if (total) {
        const String t = brief ? seconds(total) + " s" : clockText(total, false);
        txt(t, g.time.x + g.time.w - UltraOv::textW(t.c_str(), F_ROW), ty, F_ROW, kMuted);
        // the range is a button: whole signal <-> detail (also when a short signal fills the panel)
        if (hasBar(v))
            drawRange(g.range, stamp(v.view) + " \xE2\x80\x93 " + stamp(v.view + v.span) + (brief || v.span < 1000000 ? " s" : ""),
                      nextSpan(v) < v.span, pressed == 5);
        else if (nextSpan(v) < total) drawRange(g.range, "Detail", true, pressed == 5);
        else centred("Impulse", W / 2, ty, F_SMALL, kMuted, 150);
    }
    // send / stop
    const bool off = v.why != nullptr;
    const uint16_t fill = off ? kDisabled : live ? kStop : pal().accent, ink = off ? 0xce59 : kDark;
    box(g.go, fill, 29);
    if (pressed == 1 && !off) outline(g.go, kWhite, 29);
    const char *label = off ? "Nur Ansicht" : live ? "Stopp" : v.state == Done ? "Erneut senden" : v.state == Halt ? "Fortsetzen"
                        : v.state == Marked ? "Ab hier senden" : "Senden";
    const int tw = UltraOv::textW(label, F_ACT), x = (W - tw - 43) / 2, gy = g.go.y + g.go.h / 2;
    icon(off ? iInfo : live ? iStop : (v.state == Marked || v.state == Halt) ? iPlay : iSend, x + 15, gy, 31, ink);
    txt(label, x + 43, gy, F_ACT, ink);
    footItem(footBox(0, 2), iBack, "Zur\xC3\xBC" "ck", pressed == 2);
    footItem(footBox(1, 2), iMore, "Mehr", pressed == 3, live);
}

static volatile bool dryNext = false;   // USB test "nav subscreen": the next send radiates nothing
static View *liveView = nullptr;        // while play() runs
static uint64_t liveFrom = 0;
// 25.12.2026: the cursor runs during the whole send. Own task on core 0; the send loop on core 1 only
// publishes its start time and never waits for the drawing. The window follows with the cursor in the middle.
struct LivePaint {
    volatile bool stop = false, done = true;
    static void loop(void *arg) {
        LivePaint &m = *static_cast<LivePaint *>(arg);
        uint64_t drawn = UINT64_MAX;
        while (!m.stop) {
            const int64_t t0 = UltraSubTx::liveT0, now = esp_timer_get_time();
            View *v = liveView;
            if (v && t0 && now > t0 && !ultraOverlayBusy() && !asleep() && UltraOv::s.px) {
                const uint64_t total = v->sig->total(), pos = min<uint64_t>(liveFrom + uint64_t(now - t0), total);
                if (pos != drawn) {
                    v->pos = drawn = pos;
                    if (v->span < total && pos > v->view + v->span / 2) v->view = min<uint64_t>(pos - v->span / 2, total - v->span);
                    clear();
                    drawFile(*v, -100);
                    UltraOv::show();
                }
            }
            delay(40);
        }
        m.done = true;
        vTaskDelete(nullptr);
    }
    LivePaint() {
        done = false;
        if (xTaskCreatePinnedToCore(loop, "DpLive", 8192, this, 1, nullptr, 0) != pdPASS) done = true;
    }
    ~LivePaint() { stop = true; for (int i = 0; i < 600 && !done; ++i) delay(5); }
};

// Sends from v.pos to the end. Same radio path and checks as before (UltraSubTx::play).
static void transmit(View &v, const UltraSubRaw::Plan &plan, uint32_t hz) {
    const Signal &s = *v.sig;
    if (v.state == Done) v.pos = 0;
    size_t k = s.find(v.pos);
    uint64_t from = v.pos;
    if (s.seg[k] < 0) {                       // inside a pause: begin with the next pulse
        ++k;
        if (k >= s.n) { k = 0; from = 0; } else from = s.at(k);
    }
    const size_t count = plan.n - k;
    UltraSubRaw::Plan q = plan;               // same memory, no copy: long files need it all
    q.seg = plan.seg + k; q.n = q.cap = count;
    q.first = max<int32_t>(1, q.seg[0] - int32_t(from - s.at(k)));
    q.spanUs = 0; q.onUs = 0; q.pulses = 0;
    for (size_t i = 0; i < count; ++i) {
        const int32_t x = i ? q.seg[i] : q.first;
        const uint32_t d = uint32_t(x > 0 ? x : -x);
        if (x > 0) { q.onUs = q.onUs > UINT32_MAX - d ? UINT32_MAX : q.onUs + d; ++q.pulses; }
        q.spanUs += d;
    }
    const bool dry = dryNext;
    dryNext = false;
    const WavGeom g = geom();
    v.origin = from; v.pos = from; v.state = Live; v.follow = true; v.note = "";
    if (v.pos < v.view || v.pos >= v.view + v.span) v.view = min<uint64_t>(v.pos, s.total() - v.span);
    clear();
    drawFile(v, -100);
    UltraOv::show();
    liveView = &v; liveFrom = from;
    UltraSubTx::Stats st;
    const char *res = nullptr;
    bool ran = false;
    UltraSubTx::stopTop = g.go.y;
    { LivePaint painter;
    UltraMeter::withRadio([&](Module &mod, SX1262 &radio) -> const char * {
        ran = true;
        ultraToolStatus("Senden .sub");
        res = UltraSubTx::play(mod, radio, q, hz, dry, st);
        return nullptr;
    }, "Senden"); }
    UltraSubTx::stopTop = 0;
    liveView = nullptr;
    if (!ran) v.state = Ready;
    else if (!res) { v.state = Done; v.pos = s.total(); }
    else if (st.aborted) { v.state = Halt; v.pos = min(from + uint64_t(st.ms) * 1000, s.total()); }
    else { v.state = Ready; v.note = res; }
    ultraToolStatus(v.state == Done ? "Gesendet" : "bereit");
    // The finger on «Stopp» and the back key belong to the send, not to the window. 25.12.2026: wait until the
    // finger is gone; before, its release counted as a tap on «Senden» (same place) and the watch sent again.
    for (uint32_t t = millis(), up = t; millis() - t < 5000 && millis() - up < 120;) { if (UltraMeter::contact.down) up = millis(); delay(10); }
    rawOn(true);
    if (v.state == Done) ultraHapticTick();
}

static String dirOf(const String &p) { const int i = p.lastIndexOf('/'); return i <= 0 ? String("/") : p.substring(0, i); }
// 28.12.2026: recordings live in /SubGHz/Aufnahmen/<day>/<signal>/<file>; older ones directly in <day>.
// 30.12.2026: the Frequenzfinder has the same tree in its own folder.
static const char *const kRec = "/SubGHz/Aufnahmen/";
static const char *const kFind = "/SubGHz/Frequenzfinder/";
static const char *recRoot(const String &p) { return p.startsWith(kRec) ? kRec : p.startsWith(kFind) ? kFind : nullptr; }
static String recDay(const String &p) {
    const char *root = recRoot(p);
    if (!root) return "";
    const int a = strlen(root), b = p.indexOf('/', a);
    return b < 0 ? p.substring(a) : p.substring(a, b);
}
static bool isDayDir(const String &d) { const char *root = recRoot(d); return root && d.indexOf('/', strlen(root)) < 0; }
static bool isSignalDir(const String &d) { return recRoot(d) && isDayDir(dirOf(d)); }
static void dropEmptySignal(const String &d) { if (isSignalDir(d) && UltraMeter::emptyFolder(d.c_str())) SD.rmdir(d); }
static String durationText(uint64_t us) {
    char b[24];
    if (us < 60000000) snprintf(b, sizeof b, "%lu,%lu s", (unsigned long)(us / 1000000), (unsigned long)(us % 1000000 / 100000));
    else snprintf(b, sizeof b, "%lu:%02lu", (unsigned long)(us / 60000000), (unsigned long)(us / 1000000 % 60));
    return b;
}
static void fileInfoPanel(const String &path, const UltraSub::Summary &meta, size_t size, const char *why, uint64_t total) {
    char mhz[28];
    snprintf(mhz, sizeof mhz, "%lu,%03lu MHz", (unsigned long)(meta.hz / 1000000), (unsigned long)(meta.hz % 1000000 / 1000));
    String preset(meta.preset);
    if (preset.startsWith("FuriHalSubGhzPreset")) preset.remove(0, strlen("FuriHalSubGhzPreset"));
    const String hint = String(meta.raw ? "Impulsdatei" : "Key") + " \xC2\xB7 " + meta.protocol + "\n" + mhz + " \xC2\xB7 " + durationText(total) +
                        "\n" + preset + " \xC2\xB7 " + String((unsigned long)size) + " Bytes\n" + dirOf(path) + "\n" +
                        (why ? why : "Senden m\xC3\xB6glich");
    panel("Dateiinfo", leaf(path), iWave, leaf(path), hint, nullptr, 0, false);
}

#include "ultra_sub_text.h"
#include "ultra_text.inc"
// «Mehr» of one file: every action for every file.
enum More { MoreStay, MoreGone, MoreChanged };
static bool signalName(const String &n);
// copy / move: the module folder or its archive, then a confirmation; any other folder as before
static void targetScreen(FS &fs, const String &path, bool move) {
    const bool signal = signalName(leaf(path));
    const char *places[] = {signal ? "/SubGHz" : "/WiFi", signal ? "/SubGHz/Archiv" : "/WiFi/Archiv"};
    for (;;) {
        std::vector<Row> rows;
        std::vector<String> dest;
        for (const char *p : places) {
            if (move && &fs == (FS *)&SD && dirOf(path) == p) continue;
            const bool same = dirOf(path) == p;
            rows.push_back({iFolder, leaf(p), "SD \xC2\xB7 " + String(p) + (same ? " \xC2\xB7 Kopie" : ""), 0});
            dest.push_back(p);
        }
        rows.push_back({iFolder, "Andere Ordner", "SD-Karte oder Uhr", 0});
        rows.push_back({iBack, "Abbrechen", "", 0});
        const int a = listScreen(leaf(path), move ? "Verschieben" : "Kopieren", rows, -1);
        if (a < 0 || a == (int)rows.size() - 1 || returnToMenu) return;
        if (a == (int)dest.size()) { rawOn(false); watchMoveCopy(fs, path, move); return; }
        const String hint = "Ziel auf SD\n" + dest[a] + (move ? "\nVon " + path : String("\nOriginal bleibt erhalten."));
        if (panel(leaf(path), move ? "Verschieben" : "Kopieren", 0, leaf(path), hint, move ? "Hierhin verschieben" : "Hier kopieren",
                  move ? iMove : iCopy, false) != 1) continue;
        ultraTransfer(fs, path, SD, dest[a], move);
        return;
    }
}
// Deletes one file after a question, also a damaged one that no viewer opens (hold in a list, user 30.12.2026).
// A hit of the Frequenzfinder is one signal with two files («Original» and «_ohne»): both go, otherwise the other
// one stays behind as a second signal. true = gone.
static bool deleteFile(FS &fs, const String &path) {
    const bool sd = &fs == (FS *)&SD;
    std::vector<String> all = {path};
    if (sd && path.startsWith(kFind) && path.endsWith(".sub")) {
        const String base = path.substring(0, path.length() - (path.endsWith("_ohne.sub") ? 9 : 4));
        for (const char *e : {".sub", "_ohne.sub"}) if (base + e != path && fs.exists(base + e)) all.push_back(base + e);
    }
    if (panel("Datei entfernen", "L\xC3\xB6schen?", 0, leaf(path), String(sd ? "SD" : "Uhr") + " \xC2\xB7 " + dirOf(path) +
              (all.size() > 1 ? "\n\nSignal mit beiden Fassungen l\xC3\xB6schen?" : "\n\nDiese Datei l\xC3\xB6schen?"),
              "L\xC3\xB6schen", iDel, true) != 1) return false;
    bool ok = true;
    for (auto &p : all) {
        const bool gone = !fs.exists(p) || fs.remove(p);
        ok &= gone;
        if (gone && sd && isFav(p)) setFav(p, false);
    }
    Serial.printf("[Dp] rm %s n=%u ok=%d\n", path.c_str(), unsigned(all.size()), int(ok));
    if (!ok) displayError("L\xC3\xB6schen fehlgeschlagen", true);
    if (sd) dropEmptySignal(dirOf(path));
    return !fs.exists(path);
}

static More moreMenu(FS &fs, String &path, const std::function<void()> &info) {
    int focus = -1;
    for (;;) {
        const bool sd = &fs == (FS *)&SD;
        const bool fav = sd && isFav(path);
        const String name = leaf(path);
        String low = path;
        low.toLowerCase();
        const bool text = low.endsWith(".sub");   // E5: right foot button
        auto tile = [&](int i) {
            if (!wide()) return Box{24 + (i % 2) * 186, 81 + (i / 2) * 116, 176, 107};
            return Box{24 + (i % 3) * 154, 72 + (i / 3) * 138, 146, 128};
        };
        const char *labels[] = {fav ? "Gemerkt" : "Favorit", "Dateiinfo", "Kopieren", "Umbenennen", "Verschieben", "L\xC3\xB6schen"};
        const int icons[] = {fav ? iStarOn : iStar, iInfo, iCopy, iEdit, iMove, iDel};
        const int a = choose("Mehr", [&](int pressed) {
            head(name, "Mehr");
            for (int i = 0; i < 6; ++i) {
                const Box b = tile(i);
                box(b, i == pressed || i == focus ? pal().active : pal().surface, 25);
                const uint16_t c = i == 5 ? kDanger : (i == 0 && fav) ? kStar : (i % 2 ? pal().secondary : pal().accent);
                icon(icons[i], b.x + b.w / 2, b.y + b.h / 2 - 13, 28, c);
                centred(labels[i], b.x + b.w / 2, b.y + b.h / 2 + 18, F_FOOT, i == 5 ? kDanger : kWhite, b.w - 8);
            }
            footItem(footBox(0, text ? 2 : 1), iBack, "Zur\xC3\xBC" "ck", pressed == 6);
            if (text) {
                const Box exportBox = footBox(1, 2);
                box(exportBox, pal().active, 24);
                footItem(exportBox, iFile, "Als Text", pressed == 7);
                if (pressed == 7) outline(exportBox, pal().accent, 24);
            }
        }, [&]() {
            std::vector<Hit> h;
            for (int i = 0; i < 6; ++i) h.push_back({tile(i), i, labels[i]});
            h.push_back({footBox(0, text ? 2 : 1), 6, "Zur\xC3\xBC" "ck"});
            if (text) h.push_back({footBox(1, 2), 7, "Als Text"});
            return h;
        });
        if (a == Back || a == 6 || a == Quit || returnToMenu || ultraStopping()) return MoreStay;
        if (a < 0) continue;
        focus = a;
        if (a == 7) textExport(fs, path);
        else if (a == 0) {
            if (sd) setFav(path, !fav);
            else displayInfo("Favoriten nur f\xC3\xBCr die SD-Karte", true);
        } else if (a == 1) info();
        else if (a == 2) targetScreen(fs, path, false);
        else if (a == 3) {
            String renamed;
            if (watchRenameFile(fs, path, &renamed)) {
                const String to = path.substring(0, path.lastIndexOf('/') + 1) + renamed;
                if (fav) setFav(path, true, to);
                Last l = lastRead();
                if (sd && l.path == path) { l.path = to; lastWrite(l); }
                path = to;
                return MoreChanged;
            }
        } else if (a == 4) {
            ultraMovedTo = "";
            targetScreen(fs, path, true);
            if (!fs.exists(path)) {
                if (fav) setFav(path, ultraMovedTo.length() > 0, ultraMovedTo);
                Last l = lastRead();
                if (sd && l.path == path) { l.path = ultraMovedTo; lastWrite(l); }
                if (sd) dropEmptySignal(dirOf(path));
                return MoreGone;
            }
        } else if (a == 5) {
            if (deleteFile(fs, path)) return MoreGone;
        }
    }
}

// The file window of one .sub. resume = opened through «Zuletzt».
static void fileWindow(FS &fs, String path, bool resume) {
    UltraViewing viewing;
    ultraRecentAdd(fs, path);
    for (;;) {
        File f = fs.open(path, FILE_READ);
        if (!f || f.isDirectory()) { if (f) f.close(); displayError("Datei fehlt", true); return; }
        const size_t n = f.size();
        // one parse for view and sending; files outside the send bands are shown too. Any length (25.12.2026).
        UltraSub::Summary meta;
        UltraSubTx::Loaded tx;
        if (n > 1024 * 1024) displayInfo("L\xC3\xA4" "dt ...", false);
        const char *why = UltraSubTx::loadFile(f, meta, tx, true);
        f.close();
        if (why && !tx.plan.seg) { displayError(why, true); return; }
        Signal sig;
        if (!why && !sig.take(tx.plan.seg, tx.plan.n)) why = "RAM fehlt";
        Serial.printf("[Dp] sub %u B, %u Flanken, %llu us, PSRAM frei %u, %s\n", unsigned(n), unsigned(sig.n), sig.total(),
                      unsigned(ESP.getFreePsram()), why ? why : "bereit");
        View v;
        v.name = leaf(path); v.hz = meta.hz; v.sig = &sig; v.why = why;
        const uint64_t total = sig.total();
        const uint64_t minSpan = minSpanOf(sig);
        v.span = sig.firstSpan();
        const bool sd = &fs == (FS *)&SD;
        if (resume && sd) {
            const Last l = lastRead();
            if (l.path == path && l.size == n && l.pos < total && l.span >= minSpan && l.view + l.span <= total) {
                v.pos = v.origin = l.pos; v.view = l.view; v.span = l.span; v.state = l.pos ? Marked : Ready;
            }
        }
        auto remember = [&]() {
            if (!sd) return;
            Last l;
            l.path = path; l.size = n;
            l.pos = v.state == Done ? 0 : v.pos; l.view = v.state == Done ? 0 : v.view; l.span = v.span;
            lastWrite(l);
        };
        remember();
        bool again = false;
        if (!open()) return;
        {
            RawScope raw;
            int pressed = -100, last = 0, fx = 0, fy = 0, mode = 0;   // mode 1 wave, 2 bar
            bool moved = false, multi = false, redraw = true;
            float dist0 = 0;
            uint64_t anchor = 0, span0 = 0;
            auto window = [&](uint64_t span, int64_t start) {
                if (!total) return;
                v.span = constrain(span, minSpan, total);
                v.view = uint64_t(std::max<int64_t>(0, std::min<int64_t>(start, int64_t(total - v.span))));
                v.follow = false;
            };
            auto scope = [&]() {
                if (!total) return;
                const uint64_t len = nextSpan(v);   // around the cursor while it is visible, else around the middle
                const uint64_t c = v.pos >= v.view && v.pos <= v.view + v.span ? v.pos : v.view + v.span / 2;
                window(len, int64_t(c) - int64_t(len / 2));
            };
            while (!ultraStopping() && !returnToMenu) {
                if (ultraShowAlarm() || ultraMenuRest()) redraw = true;
                if (redraw && !asleep()) {
                    open();
                    std::vector<Option> rows;
                    for (const char *nm : {"Senden", "Zur\xC3\xBC" "ck", "Mehr", "Anfang", "Ausschnitt", "Vergr\xC3\xB6ssern", "Verkleinern"})
                        rows.push_back({nm, []() {}});
                    clear();
                    drawFile(v, pressed);
                    UltraOv::show();
                    ultraPublish(rows, v.name, 0);
                    redraw = false;
                }
                const WavGeom g = geom();
                int act = -1;
                inputLock();
                const bool esc = EscPress;
                const int forced = forceMenuOption;
                forceMenuOption = -1;
                EscPress = false; SelPress = false; NextPress = false; PrevPress = false; NextPagePress = false; PrevPagePress = false;
                AnyKeyPress = false;
                inputUnlock();
                if (esc) break;
                if (forced >= 0) act = forced + 1;
                UltraRawEvent ev;
                while (act < 0 && ultraRawPop(ev)) {
                    const int nn = ev.n, x = ev.x[0], y = ev.y[0], x2 = ev.x[1];
                    const int wx = g.wave.x, ww = g.wave.w;
                    const bool big = hasBar(v);
                    const Box detail{g.wave.x, g.wave.y, g.wave.w, g.wave.h - (big ? 46 : 0)};
                    if (nn && !last) {
                        fx = x; fy = y; moved = multi = false; mode = 0; pressed = -100;
                        if (big && g.bar.hit(x, y, 6) && total) mode = 2;
                        else if (detail.hit(x, y) && total) mode = 1;
                        else if (g.go.hit(x, y)) pressed = 1;
                        else if (footBox(0, 2).hit(x, y)) pressed = 2;
                        else if (footBox(1, 2).hit(x, y)) pressed = 3;
                        else if (g.zero.hit(x, y)) pressed = 4;
                        else if (g.range.hit(x, y)) pressed = 5;
                        anchor = v.view; span0 = v.span;
                        if (pressed != -100) { ultraHapticTick(); redraw = true; }
                    } else if (nn == 2 && mode) {   // any direction; on the overview around the middle of the view
                        if (!multi && mode == 2) v.view = anchor;   // undo the jump of the first finger
                        const float dist = max(12.f, hypotf(x2 - x, ev.y[1] - y));
                        const float mid = mode == 2 ? 0.5f : constrain((x + x2) / 2.f - wx, 0.f, float(ww)) / ww;
                        if (!multi) { multi = true; dist0 = dist; span0 = v.span; anchor = v.view + uint64_t(mid * v.span); }
                        const uint64_t len = uint64_t(constrain(double(span0) * dist0 / dist, double(minSpan), double(total)));
                        window(len, int64_t(anchor) - int64_t(mid * len));
                        redraw = true;
                    } else if (nn == 1 && !multi && last) {
                        if (!moved && max(abs(x - fx), abs(y - fy)) > 10) { moved = true; if (pressed != -100) { pressed = -100; redraw = true; } }
                        if (mode == 2) { window(v.span, int64_t(double(constrain(x - g.bar.x, 0, g.bar.w)) / g.bar.w * total) - int64_t(v.span / 2)); redraw = true; }
                        else if (mode == 1 && moved) { window(span0, int64_t(anchor) - int64_t(double(x - fx) / ww * span0)); redraw = true; }
                    }
                    if (!nn && last) {
                        if (mode == 1 && !moved && !multi && !why) {
                            v.pos = min(v.view + uint64_t(constrain(fx - wx, 0, ww)) * v.span / ww, total ? total - 1 : 0);
                            v.origin = v.pos; v.state = v.pos ? Marked : Ready; v.note = ""; ultraHapticTick();
                        } else if (mode == 2 && !moved && !multi) window(v.span, int64_t(double(constrain(fx - g.bar.x, 0, g.bar.w)) / g.bar.w * total) - int64_t(v.span / 2));
                        else if (pressed != -100) act = pressed;
                        pressed = -100; mode = 0; multi = false; redraw = true;
                    }
                    last = nn;
                }
                if (act == 1 && !why && total) { transmit(v, tx.plan, meta.hz); remember(); last = 0; redraw = true; }
                else if (act == 2) break;
                else if (act == 3) {
                    remember();
                    rawOn(false);
                    const More m = moreMenu(fs, path, [&]() { fileInfoPanel(path, meta, n, why, total); });
                    if (m == MoreGone) return;
                    if (m == MoreChanged) { again = true; break; }
                    if (!open()) return;
                    rawOn(true); last = 0; redraw = true;
                } else if (act == 4) { if (!why) { v.pos = v.origin = v.view = 0; v.state = Ready; v.note = ""; } redraw = true; }
                else if (act == 5) { scope(); redraw = true; }
                else if (act == 6 || act == 7) {
                    const uint64_t c = v.view + v.span / 2;
                    const uint64_t len = constrain(act == 6 ? v.span / 2 : v.span * 2, minSpan, max<uint64_t>(total, minSpan));
                    window(len, int64_t(c) - int64_t(len / 2));
                    redraw = true;
                }
                if (!redraw) delay(8);
            }
        }
        if (again) { resume = false; continue; }
        if (!returnToMenu) remember();
        return;
    }
}

// ---- .rssi recording of the signal meter (design «Signalstärke», hoch-ansicht.png) ----
// S20f: replaces the old player; play, ±2 s and peaks stay. Pages load while the window is open, so a
// long recording opens at once. Ausfall: too little PSRAM -> old player; bad block -> gap in the curve.
struct Level {
    File f;
    uint8_t *raw = nullptr, *kind = nullptr, *got = nullptr;   // raw 0 = gap, else -dBm * 2
    uint32_t n = 0, pages = 0, next = 0, bad = 0;
    int width = 1, khz = 0;
    uint32_t stepUs = 100000;
    bool usb = false, partial = false;
    uint8_t over[Signal::cols] = {};
    ~Level() { free(raw); if (f) f.close(); }
    static int height(uint8_t r) { return constrain(260 - int(r), 0, 200); }   // -130 .. -30 dBm
    void need(uint32_t p) {
        if (p >= pages || got[p]) return;
        got[p] = 1;
        UltraMeter::Block b;
        if (!UltraMeter::readBlock(f, p, b) || b.width() != width || b.khz() != khz) { ++bad; return; }
        for (int i = 0; i < b.count; ++i) {
            const uint32_t at = p * width + i;
            if (at >= n) break;
            raw[at] = b.raw[i]; kind[at] = b.kind[i] & 127;
            uint8_t &o = over[uint64_t(at) * Signal::cols / n];
            if (b.raw[i]) o = max<int>(o, max(6, height(b.raw[i]) * 255 / 200));
        }
    }
    void range(uint32_t a, uint32_t b) { for (uint32_t p = a / width; p <= b / width && p < pages; ++p) need(p); }
    bool more() { while (next < pages && got[next]) ++next; if (next >= pages) return false; need(next); return true; }
    // 0 ok, 1 nothing to show, 2 no memory
    int load(const String &path) {
        f = SD.open(path, FILE_READ);
        UltraMeter::Block b;
        if (!f || f.isDirectory() || !UltraMeter::readBlock(f, 0, b) || !b.count) return 1;
        width = b.width(); khz = b.khz(); usb = b.usb; stepUs = b.magic[3] == 3 ? 1000 : 100000;
        const size_t stride = b.stride();
        pages = f.size() / stride;
        const bool lastOk = UltraMeter::readBlock(f, pages - 1, b);
        partial = f.size() % stride || !lastOk || !b.final;
        if (!lastOk && pages > 1) { --pages; if (!UltraMeter::readBlock(f, pages - 1, b)) b.count = width; }
        n = (pages - 1) * width + b.count;
        raw = (uint8_t *)heap_caps_calloc(size_t(n) * 2 + pages, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!raw) return 2;
        kind = raw + n; got = kind + n;
        return 0;
    }
    // Peak = received packet or at least 10 dB above the median of its page (rule of the old player).
    bool peak(uint32_t from, int dir, uint32_t &out) {
        uint32_t page = UINT32_MAX;
        int limit = 0;
        auto hot = [&](int64_t s) {
            const uint32_t p = uint32_t(s) / width;
            if (p != page) {
                need(p); page = p;
                uint8_t v[UltraMeter::columns]; int c = 0;
                for (uint32_t i = p * width; i < min<uint32_t>(n, (p + 1) * width); ++i) if (raw[i]) v[c++] = raw[i];
                limit = 0;
                if (c) { std::nth_element(v, v + c / 2, v + c); limit = int(v[c / 2]) - 20; }
            }
            return raw[s] && (kind[s] || raw[s] <= limit);
        };
        int64_t s = from;
        while (s >= 0 && s < n && hot(s)) s += dir;
        while (s >= 0 && s < n && !hot(s)) s += dir;
        if (s < 0 || s >= n) return false;
        int64_t best = s;
        for (; s >= 0 && s < n && hot(s); s += dir)
            if ((kind[s] && !kind[best]) || (!!kind[s] == !!kind[best] && raw[s] < raw[best])) best = s;
        out = uint32_t(best);
        return true;
    }
};
struct LevelView { uint32_t pos = 0, view = 0, span = 1; bool playing = false; String note; };
static uint32_t nextSpan(const Level &l, const LevelView &v) {   // smallest view 20 values, detail = 8 s
    const uint32_t total = max<uint32_t>(l.n - 1, 1), least = min<uint32_t>(total, 20);
    return uint32_t(ultraZoomNext(v.span, total, least, max<uint32_t>(least, min<uint32_t>(total, 8000000 / l.stepUs))));
}
static Box levelButton(int i) {   // previous peak | -2 s | play | +2 s | next peak, on the row of the send button
    const WavGeom g = geom();
    const int w = (g.wave.w - 4 * 8) / 5;
    return Box{g.wave.x + i * (w + 8), g.go.y, w, g.go.h};
}
static void drawLevel(const String &name, const Level &l, const LevelView &v, int pressed) {
    const WavGeom g = geom();
    const Box &d = g.wave;
    const uint32_t total = max<uint32_t>(l.n - 1, 1);
    const uint64_t totalUs = uint64_t(total) * l.stepUs, spanUs = uint64_t(v.span) * l.stepUs;
    const bool big = totalUs > 8000000 || v.span < total;
    const int dh = d.h - (big ? 46 : 0), my = wide() ? 82 : 93, ty = g.time.y + g.time.h / 2;
    head(String("Signalst\xC3\xA4rke \xC2\xB7 ") + (l.usb ? "USB-C" : "Intern"), name);
    char b[40];
    snprintf(b, sizeof b, "%d,%03d MHz", l.khz / 1000, l.khz % 1000);
    txt(b, wide() ? 32 : 28, my, F_FOOT, kWhite);
    uint32_t at = v.pos;   // S20g: within a small hole show the neighbouring level
    for (uint32_t i = 1; !l.raw[at] && i <= 20000 / l.stepUs; ++i) {
        if (v.pos >= i && l.raw[v.pos - i]) at = v.pos - i;
        else if (v.pos + i < l.n && l.raw[v.pos + i]) at = v.pos + i;
    }
    const uint8_t r = l.raw[at], k = l.kind[at];
    String status = v.note;
    if (!status.length()) {
        if (r) snprintf(b, sizeof b, "-%d dBm", (r + 1) / 2);
        status = r ? String(b) : String("L\xC3\xBC" "cke");
        if (k) status += String(" \xC2\xB7 ") + UltraMeter::kindName(k);
    }
    const uint16_t sc = v.note.length() ? kStop : pal().secondary;
    const int stw = min(UltraOv::textW(status.c_str(), F_SUB), 210), sx = sw() - (wide() ? 32 : 28) - stw;
    icon(v.note.length() ? iInfo : iMeter, sx - 17, my, 19, sc);
    txt(status, sx, my, F_SUB, sc, 210);

    drawPanel(d, dh);
    auto yAt = [&](int raw) { return d.y + dh * 0.9f - Level::height(raw) * (dh * 0.8f) / 200; };
    auto xAt = [&](uint32_t i) { return d.x + float(i - v.view) * d.w / v.span; };
    const uint32_t end = min<uint32_t>(l.n - 1, v.view + v.span);
    {
        Ink ink(pal().accent);
        float px = -1, py = 0;
        // S20g: a line through the strongest level; holes up to 20 ms are only the old polling grid.
        const uint32_t join = max<uint32_t>(1, 20000 / l.stepUs);
        uint32_t lastAt = 0;
        if (v.span <= uint32_t(d.w)) {
            for (uint32_t i = v.view; i <= end; ++i) {
                if (!l.raw[i]) continue;
                const float x = xAt(i), y = yAt(l.raw[i]);
                if (px >= 0 && i - lastAt <= join) line(px, py, x, y, 1.3f);
                else line(x, y, x + 1, y, 1.3f);
                px = x; py = y; lastAt = i;
            }
        } else {   // more samples than pixels: line along the strongest per 2 px
            for (int c = 0; c < d.w / 2; ++c) {
                const uint32_t a = v.view + uint64_t(v.span) * c * 2 / d.w, e = min<uint32_t>(end, v.view + uint64_t(v.span) * (c * 2 + 2) / d.w);
                int hi = 255;
                uint32_t firstAt = 0, finalAt = 0;
                for (uint32_t i = a; i <= e; ++i)
                    if (l.raw[i]) {
                        if (hi == 255) firstAt = i;
                        finalAt = i;
                        hi = min<int>(hi, l.raw[i]);
                    }
                if (hi == 255) continue;
                const float x = d.x + c * 2;
                if (px >= 0 && (firstAt <= lastAt || firstAt - lastAt <= join)) line(px, py, x, yAt(hi), 1.3f);
                else line(x, yAt(hi), x + 1, yAt(hi), 1.3f);
                px = x; py = yAt(hi); lastAt = finalAt;
            }
        }
    }
    int lastDot = -100;
    for (uint32_t i = v.view; i <= end; ++i)
        if (l.kind[i] && l.raw[i]) {   // received packets
            const int x = int(xAt(i)), y = int(yAt(l.raw[i]));
            if (x - lastDot < 6) continue;
            UltraOv::pill({x - 4, y - 4, 9, 9}, kStar, 255, 4);
            lastDot = x;
        }
    if (big) drawOverview(g.bar, l.over, v.view, v.span, total, v.pos);
    if (v.pos >= v.view && v.pos <= v.view + v.span) drawCursor(d, dh, int(xAt(v.pos)));

    auto stamp = [&](uint64_t us) {
        if (totalUs < 60000000 || spanUs < 1000000) return secText(us, min(totalUs, spanUs));
        return clockText(us, spanUs < 10000000);
    };
    const uint64_t posUs = uint64_t(v.pos) * l.stepUs;
    const bool brief = totalUs < 60000000;
    if (v.pos) icon(iRestart, g.time.x + 9, ty, 19, pal().accent);
    txt(brief ? secText(posUs, totalUs) + " s" : clockText(posUs), g.time.x + (v.pos ? 24 : 0), ty, F_ROW, pal().accent);
    const String t = brief ? secText(totalUs, totalUs) + " s" : clockText(totalUs, false);
    txt(t, g.time.x + g.time.w - UltraOv::textW(t.c_str(), F_ROW), ty, F_ROW, kMuted);
    if (big) drawRange(g.range, stamp(uint64_t(v.view) * l.stepUs) + " \xE2\x80\x93 " + stamp(uint64_t(v.view + v.span) * l.stepUs) +
                       (brief || spanUs < 1000000 ? " s" : ""), nextSpan(l, v) < v.span, pressed == 9);
    else if (nextSpan(l, v) < total) drawRange(g.range, "Detail", true, pressed == 9);
    else centred("Verlauf", sw() / 2, ty, F_SMALL, kMuted, 150);

    for (int i = 0; i < 5; ++i) {
        const Box q = levelButton(i);
        const int cx = q.x + q.w / 2, cy = q.y + q.h / 2;
        box(q, i == 2 ? pal().accent : pressed == i + 1 ? pal().active : pal().surface, 22);
        if (pressed == i + 1) outline(q, i == 2 ? kWhite : pal().accent, 22);
        if (i == 0 || i == 4) {
            icon(i ? iNext : iBack, cx, cy - 12, 22, pal().accent);
            centred("Spitze", cx, cy + 17, F_SMALL, kWhite, q.w - 4);
        } else if (i != 2) centred(i == 1 ? "-2 s" : "+2 s", cx, cy, F_FOOT, kWhite, q.w - 4);
        else if (v.playing) {
            UltraOv::pill({cx - 11, cy - 13, 8, 26}, kDark, 255, 2);
            UltraOv::pill({cx + 3, cy - 13, 8, 26}, kDark, 255, 2);
        } else icon(iPlay, cx, cy, 34, kDark);
    }
    footItem(footBox(0, 2), iBack, "Zur\xC3\xBC" "ck", pressed == 6);
    footItem(footBox(1, 2), iMore, "Mehr", pressed == 7);
}
static void levelWindow(String path) {
    ultraRecentAdd(SD, path);
    UltraViewing viewing;
    for (;;) {
        Level l;
        const int err = l.load(path);
        if (err == 1) { displayError("Keine Messwerte", true); return; }
        if (err || !open()) { l.f.close(); UltraMeter::review(path); return; }
        const uint32_t total = max<uint32_t>(l.n - 1, 1), minSpan = min<uint32_t>(total, 20);
        LevelView v;
        v.span = max<uint32_t>(minSpan, total);   // S20g: opens with the whole recording
        Serial.printf("[Dp] rssi %d kHz, %lu Werte, %lu Seiten, Schritt %lu us\n", l.khz, (unsigned long)l.n, (unsigned long)l.pages,
                      (unsigned long)l.stepUs);
        bool again = false;
        {
            RawScope raw;
            int pressed = -100, last = 0, fx = 0, fy = 0, mode = 0;   // mode 1 curve, 2 overview
            bool moved = false, multi = false, redraw = true;
            float dist0 = 1;
            double anchor = 0;
            uint32_t view0 = 0, span0 = 0, base = 0, baseMs = 0, noteAt = 0, drawnMs = 0;
            auto window = [&](double span, double start) {
                v.span = uint32_t(constrain(span, double(minSpan), double(total)));
                v.view = uint32_t(constrain(start, 0.0, double(total - v.span)));
                redraw = true;
            };
            auto seek = [&](int64_t p) {
                v.pos = uint32_t(constrain(p, int64_t(0), int64_t(l.n - 1)));
                base = v.pos; baseMs = millis();
                if (v.pos < v.view || v.pos > v.view + v.span) window(v.span, double(v.pos) - v.span / 2.0);
                redraw = true;
            };
            while (!ultraStopping() && !returnToMenu) {
                if (ultraShowAlarm() || ultraMenuRest()) redraw = true;
                const uint32_t now = millis();
                if (v.playing) {
                    previousMillis = now;
                    const uint32_t p = min<uint64_t>(l.n - 1, base + uint64_t(now - baseMs) * 1000 / l.stepUs);
                    if (p != v.pos) {
                        v.pos = p; redraw = true;
                        if (v.pos > v.view + v.span) window(v.span, v.pos);
                    }
                    if (p == l.n - 1) { v.playing = false; redraw = true; }
                }
                if (v.note.length() && now - noteAt > 1500) { v.note = ""; redraw = true; }
                if (redraw && !asleep()) {
                    open();
                    std::vector<Option> rows;
                    for (const char *nm : {"Spitze davor", "-2 s", "Abspielen", "+2 s", "Spitze danach", "Zur\xC3\xBC" "ck", "Mehr", "Anfang",
                                           "Ausschnitt", "Vergr\xC3\xB6ssern", "Verkleinern"})
                        rows.push_back({nm, []() {}});
                    l.need(v.pos / l.width);
                    if (v.span <= 20000) l.range(v.view, v.view + v.span);   // a wide view fills up while loading
                    clear();
                    drawLevel(leaf(path), l, v, pressed);
                    UltraOv::show();
                    ultraPublish(rows, leaf(path), 0);
                    redraw = false;
                    drawnMs = now;
                }
                const WavGeom g = geom();
                const bool big = uint64_t(total) * l.stepUs > 8000000 || v.span < total;
                const Box detail{g.wave.x, g.wave.y, g.wave.w, g.wave.h - (big ? 46 : 0)};
                int act = -1;
                inputLock();
                const bool esc = EscPress;
                const int forced = forceMenuOption;
                forceMenuOption = -1;
                EscPress = false; SelPress = false; NextPress = false; PrevPress = false; NextPagePress = false; PrevPagePress = false;
                AnyKeyPress = false;
                inputUnlock();
                if (esc) break;
                if (forced >= 0) act = forced + 1;
                UltraRawEvent ev;
                while (act < 0 && ultraRawPop(ev)) {
                    const int nn = ev.n, x = ev.x[0], y = ev.y[0], ww = g.wave.w;
                    auto barTo = [&](int bx) { window(v.span, double(constrain(bx - g.bar.x, 0, g.bar.w)) / g.bar.w * total - v.span / 2.0); };
                    if (nn && !last) {
                        fx = x; fy = y; moved = multi = false; mode = 0; pressed = -100;
                        if (big && g.bar.hit(x, y, 6)) mode = 2;
                        else if (detail.hit(x, y)) mode = 1;
                        else if (footBox(0, 2).hit(x, y)) pressed = 6;
                        else if (footBox(1, 2).hit(x, y)) pressed = 7;
                        else if (g.zero.hit(x, y)) pressed = 8;
                        else if (g.range.hit(x, y)) pressed = 9;
                        else for (int i = 0; i < 5; ++i) if (levelButton(i).hit(x, y, 4)) { pressed = i + 1; break; }
                        view0 = v.view; span0 = v.span;
                        if (pressed != -100) { ultraHapticTick(); redraw = true; }
                    } else if (nn == 2 && mode) {
                        if (!multi && mode == 2) v.view = view0;
                        const float dist = max(12.f, hypotf(ev.x[1] - x, ev.y[1] - y));
                        const float mid = mode == 2 ? 0.5f : constrain((x + ev.x[1]) / 2.f - g.wave.x, 0.f, float(ww)) / ww;
                        if (!multi) { multi = true; dist0 = dist; span0 = v.span; anchor = v.view + double(mid) * v.span; }
                        const double len = constrain(double(span0) * dist0 / dist, double(minSpan), double(total));
                        window(len, anchor - mid * len);
                    } else if (nn == 1 && !multi && last) {
                        if (!moved && max(abs(x - fx), abs(y - fy)) > 10) { moved = true; if (pressed != -100) { pressed = -100; redraw = true; } }
                        if (mode == 2) barTo(x);
                        else if (mode == 1 && moved) window(span0, view0 - double(x - fx) / ww * span0);
                    }
                    if (!nn && last) {
                        if (mode == 1 && !moved && !multi) {
                            seek(int64_t(v.view + double(constrain(fx - g.wave.x, 0, ww)) * v.span / ww + 0.5));
                            ultraHapticTick();
                        } else if (mode == 2 && !moved && !multi) barTo(fx);
                        else if (pressed != -100) act = pressed;
                        pressed = -100; mode = 0; multi = false; redraw = true;
                    }
                    last = nn;
                }
                if (act == 1 || act == 5) {
                    uint32_t to = 0;
                    if (l.peak(v.pos, act == 1 ? -1 : 1, to)) seek(to);
                    else { v.note = "Keine Spitze"; noteAt = millis(); redraw = true; }
                } else if (act == 2 || act == 4) seek(int64_t(v.pos) + (act == 2 ? -1 : 1) * int64_t(2000000 / l.stepUs));
                else if (act == 3) {
                    v.playing = !v.playing;
                    seek(v.playing && v.pos + 1 >= l.n ? 0 : v.pos);
                } else if (act == 6) break;
                else if (act == 7) {
                    v.playing = false;
                    l.f.close();   // rename, move and delete need the file closed
                    rawOn(false);
                    const More m = moreMenu(SD, path, [&]() {
                        char b[40];
                        snprintf(b, sizeof b, "%d,%03d MHz", l.khz / 1000, l.khz % 1000);
                        panel("Dateiinfo", leaf(path), iMeter, leaf(path), String("Signalst\xC3\xA4rke \xC2\xB7 ") + (l.usb ? "USB-C" : "Intern") + "\n" + b +
                              " \xC2\xB7 " + durationText(uint64_t(total) * l.stepUs) + "\n" + String((unsigned long)l.n) + " Messwerte" +
                              (l.partial || l.bad ? " \xC2\xB7 unvollst\xC3\xA4ndig" : "") + "\n" + dirOf(path), nullptr, 0, false);
                    });
                    if (m == MoreGone) return;
                    if (m == MoreChanged) { again = true; break; }
                    l.f = SD.open(path, FILE_READ);
                    if (!l.f) { displayError("Datei fehlt", true); return; }
                    if (!open()) return;
                    rawOn(true); last = 0; redraw = true;
                } else if (act == 8) { seek(0); }
                else if (act == 9) {
                    const double len = nextSpan(l, v);
                    window(len, (v.pos >= v.view && v.pos <= v.view + v.span ? double(v.pos) : v.view + v.span / 2.0) - len / 2);
                } else if (act == 10 || act == 11) {
                    const double c = v.view + v.span / 2.0, len = act == 10 ? v.span / 2.0 : v.span * 2.0;
                    window(len, c - min(len, double(total)) / 2);
                }
                if (!redraw) {
                    if (l.more()) { if (!last && now - drawnMs > 700) redraw = true; if (l.next + 1 >= l.pages) redraw = true; }
                    else delay(8);
                }
            }
        }
        if (again) continue;
        return;
    }
}

// ---- lists ----
struct Entry { String path; bool rec; bool dir = false; };
static bool signalName(const String &n) {
    String e = n.substring(n.lastIndexOf('.') + 1);
    e.toLowerCase();
    return !n.startsWith(".") && (e == "sub" || e == "twp" || e == "rssi" || e == "ook");
}
// sub folders of an opened folder stand in front of its files
static void scanFolders(const String &folder, std::vector<Entry> &out) {
    std::vector<String> names;
    File d = SD.open(folder);
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            if (f.isDirectory()) { const String n = leaf(f.name()); if (!n.startsWith(".")) names.push_back(n); }
            f.close();
        }
    if (d) d.close();
    std::sort(names.begin(), names.end(), [](const String &a, const String &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    for (auto &n : names) out.push_back({folder + "/" + n, false, true});
}
static void scanDir(const String &folder, std::vector<Entry> &out, bool rec) {
    std::vector<String> names;
    File d = SD.open(folder);
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            if (!f.isDirectory()) { const String n = leaf(f.name()); if (signalName(n)) names.push_back(n); }
            f.close();
        }
    if (d) d.close();
    std::sort(names.begin(), names.end(), [&](const String &a, const String &b) {
        return rec ? UltraPick::recLess(false, a.c_str(), false, b.c_str()) : UltraPick::subLess(false, a.c_str(), false, b.c_str());
    });
    for (auto &n : names) out.push_back({folder + "/" + n, rec});
}
// one day: each signal once (its folder, or the loose file of an older recording), sorted together
static void scanDay(const String &folder, std::vector<Entry> &out) {
    std::vector<Entry> v;
    File d = SD.open(folder);
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            const String n = leaf(f.name());
            if (f.isDirectory() ? !n.startsWith(".") : signalName(n)) v.push_back({folder + "/" + n, true, bool(f.isDirectory())});
            f.close();
        }
    if (d) d.close();
    std::sort(v.begin(), v.end(), [](const Entry &a, const Entry &b) { return UltraPick::recLess(false, leaf(a.path).c_str(), false, leaf(b.path).c_str()); });
    out.insert(out.end(), v.begin(), v.end());
}
// Hold on a folder: asks, then deletes it with everything inside. The three working folders of the module stay
// (user 25.12.: «ausser funktionelle»); false = nothing happened.
static bool ownFolder(const String &d) { return d == "/SubGHz" || d == "/SubGHz/Aufnahmen" || d == UltraMeter::finderRoot || d == "/SubGHz/Archiv" || d == kTextDir; }
static bool deleteFolder(const String &dir) {
    if (ownFolder(dir)) { displayInfo("Ordner des Moduls bleibt", true); return false; }
    unsigned files = 0, folders = 0;
    File d = SD.open(dir);
    if (d && d.isDirectory()) for (File f = d.openNextFile(); f; f = d.openNextFile()) { ++(f.isDirectory() ? folders : files); f.close(); }
    if (d) d.close();
    String in = folders ? String(folders) + (isDayDir(dir) ? " Aufnahmen" : " Ordner") : String();
    if (files || !folders) in += String(in.length() ? " und " : "") + String(files) + (files == 1 ? " Datei" : " Dateien");
    if (panel("Ordner entfernen", "L\xC3\xB6schen?", 0, leaf(dir), "SD \xC2\xB7 " + dirOf(dir) + "\nInhalt: " + in + "\n\nMit allem Inhalt l\xC3\xB6schen?",
              "L\xC3\xB6schen", iDel, true) != 1) return false;
    const bool ok = deleteFromSd(SD, dir);
    auto v = favs();
    const size_t before = v.size();
    for (size_t i = v.size(); i-- > 0;) if (v[i].startsWith(dir + "/") && !SD.exists(v[i])) v.erase(v.begin() + i);
    if (v.size() != before) saveFavs(v);
    dropEmptySignal(dirOf(dir));
    Serial.printf("[Dp] rmdir %s ok=%d\n", dir.c_str(), int(ok));
    if (!ok) displayError("L\xC3\xB6schen fehlgeschlagen", true);
    return true;
}
static std::vector<Entry> allSignals() {
    std::vector<Entry> out;
    std::vector<String> days;
    File d = SD.open("/SubGHz/Aufnahmen");
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            if (f.isDirectory()) days.push_back(leaf(f.name()));
            f.close();
        }
    if (d) d.close();
    std::sort(days.begin(), days.end(), [](const String &a, const String &b) { return UltraPick::dayNum(a.c_str()) > UltraPick::dayNum(b.c_str()); });
    for (auto &n : days) scanDay("/SubGHz/Aufnahmen/" + n, out);
    // Make nested signals reachable directly without scanning the entire card.
    scanFolders("/SubGHz", out);
    scanDir("/SubGHz", out, false);
    return out;
}
// overview curve of one file (89 columns), empty if it cannot be read
static std::vector<uint8_t> miniCurve(const String &path, uint64_t &total) {
    std::vector<uint8_t> out;
    total = 0;
    File f = SD.open(path, FILE_READ);
    if (!f) return out;
    const size_t n = f.size();
    uint8_t *buf = n && n <= UltraSub::maxBytes ? UltraMeter::fileBuffer(n) : nullptr;
    const bool ok = buf && f.read(buf, n) == n;
    f.close();
    UltraSub::Summary meta;
    if (ok && !UltraSub::inspect(buf, n, meta)) {
        meta.hz = 868000000;
        UltraSubTx::Loaded l;
        Signal sig;
        if (!UltraSubTx::prepare(buf, n, meta, l) && sig.take(l.plan.seg, l.plan.n)) {
            total = sig.total();
            Signal::Walk i;
            for (int c = 0; c < 22; ++c) out.push_back(uint8_t(255 * sig.share(total * c / 22, total * (c + 1) / 22, i)));
        }
    }
    free(buf);
    return out;
}
// «Vorschau merken» (25.12.2026): the full read + pulse parse above costs ~1 s for a 1.5 MB
// file. The folder list runs it per visible file on every page view and every return, so a
// list of big files felt slow. Remember the result per file, keyed by path + size (an
// overwritten file gets a new size → it is read again). RAM only and bounded: newest entry at
// the back, oldest dropped when full. Callers copy or ignore the curve before the next call.
struct MiniCache { String path; size_t size; uint64_t total; std::vector<uint8_t> curve; };
static std::vector<MiniCache> miniCacheStore;
static const std::vector<uint8_t> &miniCurveCached(const String &path, uint64_t &total) {
    size_t size = 0;
    { File f = SD.open(path, FILE_READ); if (f) { size = f.size(); f.close(); } }
    for (size_t i = 0; i < miniCacheStore.size(); ++i)
        if (miniCacheStore[i].size == size && miniCacheStore[i].path == path) {
            total = miniCacheStore[i].total;
            if (i + 1 != miniCacheStore.size())
                std::rotate(miniCacheStore.begin() + i, miniCacheStore.begin() + i + 1, miniCacheStore.end());
            return miniCacheStore.back().curve;
        }
    uint64_t t = 0;
    std::vector<uint8_t> curve = miniCurve(path, t);
    total = t;
    constexpr size_t cap = 48;
    if (miniCacheStore.size() >= cap) miniCacheStore.erase(miniCacheStore.begin());
    miniCacheStore.push_back({path, size, t, std::move(curve)});
    return miniCacheStore.back().curve;
}
static String dayName(const String &day, const String &path) {   // «Heute», «Gestern» or date, as in the old picker
    int top = 0;
    File d = SD.open(path.startsWith(kFind) ? UltraMeter::finderRoot : "/SubGHz/Aufnahmen");
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            if (f.isDirectory()) top = max(top, UltraPick::dayNum(leaf(f.name()).c_str()));
            f.close();
        }
    if (d) d.close();
    tm date{};
    const bool clock = UltraMeter::recClock(date);
    char out[32];
    if (UltraPick::dayLabel(day.c_str(), top, clock, date.tm_mday, date.tm_mon + 1, out, sizeof out)) return out;
    return day;
}
static String subline(const Entry &e) {
    if (e.dir) {
        if (!e.rec) return "Ordner";
        std::vector<Entry> in;
        scanDir(e.path, in, true);
        const String day = dayName(recDay(e.path), e.path);
        if (in.empty()) return day + (UltraMeter::emptyFolder(e.path.c_str()) ? " \xC2\xB7 leer" : " \xC2\xB7 nur Rohdaten");
        if (in.size() == 1) return subline(in[0]);
        if (leaf(e.path).indexOf('_') < 0) {        // folder of the Frequenzfinder: one frequency, several signals
            unsigned n = 0;
            for (auto &x : in) n += !x.path.endsWith("_ohne.sub");
            return day + " \xC2\xB7 " + String(n) + (n == 1 ? " Signal" : " Signale");
        }
        String t = day;
        for (auto &x : in) if (x.path.endsWith(".sub")) {      // the original is the shortest name = first
            uint64_t us = 0;
            miniCurveCached(x.path, us);
            if (us) t += " \xC2\xB7 " + durationText(us);
            break;
        }
        return t + " \xC2\xB7 " + String((unsigned)in.size()) + " Fassungen";
    }
    File f = SD.open(e.path, FILE_READ);
    if (!f) return "Datei fehlt";
    const size_t n = f.size();
    char head[401] = {};
    f.read((uint8_t *)head, min<size_t>(n, 400));
    f.close();
    String out;
    if (e.rec) out = dayName(recDay(e.path), e.path);
    else if (const char *q = strstr(head, "Frequency:")) {
        const uint32_t hz = strtoul(q + 10, nullptr, 10);
        char b[24];
        snprintf(b, sizeof b, "%lu,%03lu MHz", (unsigned long)(hz / 1000000), (unsigned long)(hz % 1000000 / 1000));
        out = b;
    } else { out = e.path.substring(e.path.lastIndexOf('.') + 1); out.toUpperCase(); }
    out += " \xC2\xB7 ";
    uint64_t total = 0;
    if (e.path.endsWith(".sub")) miniCurveCached(e.path, total);
    if (total) out += durationText(total);
    else if (n < 1024) out += String((unsigned)n) + " B";
    else out += String((unsigned)(n / 1024)) + " KB";
    return out;
}
using Opener = std::function<void(const String &, bool)>;
// Back returns with the opened file highlighted.
static void signalList(bool favourites, const Opener &openFile, const std::function<void()> &folders, const String &dir = String()) {
    int top = 0, subTop = -1;
    String focus;
    bool reload = true;
    std::vector<Entry> list;
    std::vector<String> subs, marked;
    while (!returnToMenu && !ultraStopping()) {
        if (reload) {
            list.clear();
            marked = favs();
            if (favourites) {
                for (auto &p : marked) if (signalName(leaf(p)) && SD.exists(p)) list.push_back({p, recRoot(p) != nullptr});
            } else if (isDayDir(dir)) scanDay(dir, list);
            else if (dir.length()) {
                if (!SD.exists(dir)) return;   // its last file is gone
                scanFolders(dir, list); scanDir(dir, list, recRoot(dir) != nullptr);
            }
            else list = allSignals();
            for (size_t i = 0; i < list.size(); ++i) if (list[i].path == focus && (int(i)<top || int(i)>=top+listPerPage())) top = int(i) - listPerPage() / 2;
            reload = false; subTop = -1;
        }
        const int per = listPerPage(), n = int(list.size());
        top = constrain(top, 0, max(0, n - per));
        const int count = min(per, n - top);
        const bool scroll = n > per, jump = n > per * 3;
        if (subTop != top || (int)subs.size() != count) {   // only the newly shown lines are read from the SD
            std::vector<String> fresh((size_t)count);
            for (int i = 0; i < count; ++i) {
                const int at = top + i;
                if (subTop >= 0 && at >= subTop && at < subTop + (int)subs.size()) fresh[i] = subs[at - subTop];
                else fresh[i] = favourites ? "SD \xC2\xB7 " + dirOf(list[at].path) : subline(list[at]);
            }
            subs.swap(fresh);
            subTop = top;
        }
        String title = favourites ? String("Favoriten") : dir.length() ? (isDayDir(dir) ? dayName(leaf(dir), dir) : leaf(dir)) : String(wide() ? "SubGHz" : "Signale");
        const bool isTop = !favourites && !dir.length();
        const String range = scroll ? String(top + 1) + "-" + String(top + count) + " von " + String(n) : String();
        const char *next = jump ? "A-Z" : top + per >= n ? "Anfang" : "Weiter";
        const Box ordner = headRight(120);
        std::vector<String> labels;
        for (int i = 0; i < count; ++i) labels.push_back(leaf(list[top + i].path));
        const int a = choose(favourites ? "Favoriten" : "Signale", [&](int pressed) {
            listHead(favourites ? String("Sub-GHz") : "SD \xC2\xB7 " + (dir.length() ? dir : String("/SubGHz")), title, range, isTop ? 118 : 0);
            if (isTop) headAction(ordner, iFolder, "Ordner", pal().accent);
            for (int i = 0; i < count; ++i) {
                const Entry &e = list[top + i];
                bool star = false;
                for (auto &m : marked) star |= m == e.path || (e.dir && e.rec && m.startsWith(e.path + "/"));
                const int ico = e.dir && !e.rec ? iFolder : star ? iStarOn : e.rec ? iRec : e.path.endsWith(".rssi") ? iMeter : e.path.endsWith(".twp") ? iCube : iWave;
                drawRow(listRow(i, scroll), ico, star ? kStar : pal().accent, labels[i], subs[i], pressed == i || e.path == focus);
            }
            if (scroll) drawListBar(top, count, n);
            if (!count) {
                icon(favourites ? iStar : iFolder, sw() / 2, sh() / 2 - 45, 47, pal().accent);
                centred(favourites ? "Noch keine Favoriten" : "Keine Dateien", sw() / 2, sh() / 2 + 10, F_TILE, kWhite, sw() - 60);
                centred(favourites ? "Datei \xC2\xB7 Mehr \xC2\xB7 Favorit" : "Aufnehmen oder Ordner w\xC3\xA4hlen", sw() / 2, sh() / 2 + 45, F_SUB, kMuted, sw() - 60);
            }
            footItem(footBox(0, scroll ? 2 : 1), iBack, "Zur\xC3\xBC" "ck", pressed == 10);
            if (scroll) footItem(footBox(1, 2), jump ? iMore : iNext, next, pressed == 11);
        }, [&]() {
            std::vector<Hit> h;
            for (int i = 0; i < count; ++i) h.push_back({listRow(i, scroll), i, labels[i].c_str()});
            h.push_back({footBox(0, scroll ? 2 : 1), 10, "Zur\xC3\xBC" "ck"});
            if (scroll) { h.push_back({footBox(1, 2), 11, next}); h.push_back({listBar(), 13, "Position"}); }
            if (isTop) h.push_back({ordner, 12, "Ordner"});
            return h;
        }, scroll);
        if (a == Back || a == 10 || a == Quit) return;
        if (a == 11) {
            if (!jump) top = top + per >= n ? 0 : top + per;
            else { const int to = jumpScreen(dir.length() ? dir : String("/SubGHz"), n, [&](int i) { return leaf(list[i].path); }); if (to >= 0) top = to; }
        }
        else if (a == 13) top = barTarget(tapY, count, n);
        else if (a == SwipeUp || a == SwipeNext) top += a == SwipeUp ? scrollStep() : per;
        else if (a == SwipeDown || a == SwipePrev) top -= a == SwipeDown ? scrollStep() : per;
        else if (a == 12) { folders(); reload = true; }
        else if (a >= 0 && a < count) {
            const size_t at = top + a;
            focus = list[at].path;
            const String neighbour = at + 1 < list.size() ? list[at + 1].path : at ? list[at - 1].path : String();
            std::vector<Entry> in;
            if (list[at].dir && list[at].rec) scanDir(focus, in, true);
            if (list[at].dir && heldMs >= 600 && !ownFolder(focus)) deleteFolder(focus);
            else if (!list[at].dir && heldMs >= 600) deleteFile(SD, focus);
            else if (list[at].path == kTextDir) textList();
            else if (in.size() == 1) openFile(in[0].path, false);
            else if (list[at].dir) signalList(false, openFile, folders, list[at].path);
            else openFile(focus, false);
            if (!SD.exists(focus)) focus = neighbour;
            reload = true;
        }
    }
}

// ---- «Ordner»: the former places as rows of the design ----
static void folderScreen(const Opener &openFile, const std::function<void()> &others) {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<Row> rows = {{iFolder, "SubGHz", "Dateien auf der SD-Karte", 0}, {iFolder, "Aufnahmen", "Nach Datum", 0}};
        const bool archive = SD.exists("/SubGHz/Archiv");
        if (archive) rows.push_back({iFolder, "Archiv", "/SubGHz/Archiv", 0});
        const int texts = SD.exists(kTextDir) ? int(rows.size()) : -1;
        if (texts >= 0) rows.push_back({iFile, "Textdateien", "Bits und Zeiten", 0});
        rows.push_back({iFolder, "Andere Ordner", "SD-Karte", 0});
        const int a = listScreen("Signale", "Ordner", rows, focus);
        if (a < 0) return;
        focus = a;
        if (a == 0) signalList(false, openFile, others, "/SubGHz");
        else if (a == 1) {
            int day = -1;
            while (!returnToMenu && !ultraStopping()) {
                std::vector<String> days;
                File d = SD.open("/SubGHz/Aufnahmen");
                if (d && d.isDirectory())
                    for (File f = d.openNextFile(); f; f = d.openNextFile()) {
                        if (f.isDirectory()) days.push_back(leaf(f.name()));
                        f.close();
                    }
                if (d) d.close();
                std::sort(days.begin(), days.end(), [](const String &x, const String &y) { return UltraPick::dayNum(x.c_str()) > UltraPick::dayNum(y.c_str()); });
                std::vector<Row> list;
                for (auto &n : days) {
                    std::vector<Entry> files;
                    scanDay("/SubGHz/Aufnahmen/" + n, files);
                    list.push_back({iFolder, dayName(n, kRec), files.empty() ? String("Keine Aufnahmen") : String((unsigned)files.size()) + (files.size() == 1 ? " Aufnahme" : " Aufnahmen"), 0});
                }
                const int b = listScreen("SubGHz", "Aufnahmen", list, day);
                if (b < 0) break;
                day = b;
                if (heldMs >= 600) deleteFolder("/SubGHz/Aufnahmen/" + days[b]);
                else signalList(false, openFile, others, "/SubGHz/Aufnahmen/" + days[b]);
            }
        } else if (a == texts) textList();
        else if (archive && a == 2) signalList(false, openFile, others, "/SubGHz/Archiv");
        else others();
    }
}

// ---- «Testpaket»: four tiles ----
static void packetScreen(const std::function<void(int)> &run) {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        auto tile = [&](int i) {
            const int top = wide() ? 72 : 80, h = wide() ? 128 : 165, w = (sw() - 48 - 9) / 2;
            return Box{24 + (i % 2) * (w + 9), top + (i / 2) * (h + 9), w, h};
        };
        const char *labels[] = {"Empfangen", "Senden", "Speichern", "Paket \xC3\xB6" "ffnen"};
        const int icons[] = {iRadio, iSend, iFolder, iCube};
        const int a = choose("Testpaket", [&](int pressed) {
            head("Sub-GHz", "Testpaket");
            for (int i = 0; i < 4; ++i) {
                const Box b = tile(i);
                box(b, i == pressed || i == focus ? pal().active : pal().surface, 25);
                icon(icons[i], b.x + b.w / 2, b.y + b.h / 2 - 17, 39, i % 2 ? pal().secondary : pal().accent);
                centred(labels[i], b.x + b.w / 2, b.y + b.h / 2 + 24, F_TILE, pal().text, b.w - 8);
            }
            footItem(footBox(0, 1), iBack, "Zur\xC3\xBC" "ck", pressed == 6);
        }, [&]() {
            std::vector<Hit> h;
            for (int i = 0; i < 4; ++i) h.push_back({tile(i), i, labels[i]});
            h.push_back({footBox(0, 1), 6, "Zur\xC3\xBC" "ck"});
            return h;
        });
        if (a == Back || a == 6 || a == Quit) return;
        if (a < 0) continue;
        focus = a;
        run(a);
        ultraChildBack = false;
    }
}

// ---- Sub-GHz start ----
struct HubActions {
    std::function<void()> folders, record, meter, lora, packet, finder, remote;
    Opener openFile;
};
static Box hubBox(int i) {
    const int gap=7, height=wide()?61:63, w=sw()-48, half=(w-gap)/2;
    const bool split=i==2 || i==3 || (wide() && (i==1 || i==8));
    const int row=i==0?0:i==7?1:i==8?2:i==1?(wide()?2:3):(wide()?3:4);
    return {24+((i==3 || (wide() && i==8))?half+gap:0),(wide()?72:81)+row*(height+gap),split?half:w,height};
}
static void subMore(const HubActions &act) {   // B4 (user 29.12.): moved here from the LoRa menu
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const std::vector<Row> rows = {{iMeter, "Pegel messen", "LoRa-Einstellung", 0}, {iCube, "Testpaket", "Empfangen und senden", 0}};
        const int a = listScreen("Sub-GHz", "Mehr", rows, focus);
        if (a < 0) return;
        focus = a;
        (a == 0 ? act.lora : act.packet)();
        ultraChildBack = false;
    }
}
static void subHub(const HubActions &act) {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const Last l = lastRead();
        const bool has = l.path.length() && SD.exists(l.path);
        const Box fav = headRight(140);
        const String lastName = has ? leaf(l.path) : String("Kein Signal");
        uint64_t miniTotal = 0;
        const std::vector<uint8_t> mini = has ? miniCurveCached(l.path, miniTotal) : std::vector<uint8_t>();
        const int a = choose("Sub-GHz", [&](int pressed) {
            head("Module", "Sub-GHz", 140);
            headAction(fav, iStarOn, "Favoriten", kStar);
            Box b = hubBox(0);
            box(b, pal().accent);
            if (pressed == 0 || focus == 0) outline(b, kWhite, 24);
            icon(iFolder, b.x + 38, b.y + b.h / 2, 34, kDark);
            txt("Signal \xC3\xB6" "ffnen", b.x + 72, b.y + b.h / 2 - 13, F_ACT, kDark, b.w - 110);
            txt("Dateien und Aufnahmen", b.x + 72, b.y + b.h / 2 + 18, F_SUB, kDark, b.w - 110);
            icon(iNext, b.x + b.w - 28, b.y + b.h / 2, 20, kDark);
            auto tile = [&](int i) {
                const Box t = hubBox(i);
                box(t, pressed == i ? pal().active : pal().surface);
                if (focus == i) outline(t, pal().accent, 24);
                return t;
            };
            drawRow(hubBox(7),iRadio,pal().accent,"Frequenzfinder","Suchen und aufnehmen",focus==7||pressed==7);
            if (wide()) {
                const Box t=tile(8);
                icon(iPower,t.x+23,t.y+t.h/2,24,pal().accent);
                txt("Fernbedienungen",t.x+44,t.y+t.h/2,F_FOOT,pal().text,t.w-52);
            } else drawRow(hubBox(8),iPower,pal().accent,"Fernbedienungen","Meine und fertige",focus==8||pressed==8);
            b = tile(1);
            txt(has && l.pos ? "Zuletzt \xC2\xB7 bei " + clockText(l.pos, false) : String("Zuletzt ge\xC3\xB6" "ffnet"),
                b.x + 20, b.y + b.h / 2 - 15, F_SMALL, pal().secondary, b.w - 60);
            txt(lastName, b.x + 20, b.y + b.h / 2 + 15, F_TILE, has ? kWhite : kMuted, b.w - (wide() || mini.empty() ? 60 : 165));
            if (!wide() && !mini.empty()) {
                const int mx = b.x + b.w - 144, base = b.y + b.h / 2 + 20;
                for (size_t c = 0; c < mini.size(); ++c) rect(mx + int(c) * 4, base - 3 - mini[c] * 36 / 255, 3, 3 + mini[c] * 36 / 255, pal().accent);
                if (l.pos && miniTotal) rect(mx + int(min(l.pos, miniTotal) * 86 / miniTotal), base - 44, 2, 48, kWhite);
            }
            if (has) icon(iNext, b.x + b.w - 28, b.y + b.h / 2, 20, kMuted);
            auto half = [&](int i, int ico, uint16_t ic, const char *label) {
                const Box t = tile(i);
                const int tw = UltraOv::textW(label, F_TILE), x = t.x + (t.w - tw - 36) / 2;
                icon(ico, x + 13, t.y + t.h / 2, 28, ic);
                txt(label, x + 36, t.y + t.h / 2, F_TILE, kWhite);
            };
            half(2, iRec, kStop, "Aufnehmen");
            half(3, iMeter, pal().accent, "Messen");
            footItem(footBox(0, 2), iBack, "Zur\xC3\xBC" "ck", pressed == 5);
            footItem(footBox(1, 2), iMore, "Mehr", pressed == 4);
        }, [&]() {
            std::vector<Hit> h = {{hubBox(0), 0, "Signal \xC3\xB6" "ffnen"}, {hubBox(7),7,"Frequenzfinder"},{hubBox(1), 1, "Zuletzt"}, {hubBox(2), 2, "Aufnehmen"},
                                  {hubBox(3), 3, "Messen"}, {footBox(1, 2), 4, "Mehr"}, {footBox(0, 2), 5, "Zur\xC3\xBC" "ck"},
                                  {fav, 6, "Favoriten"}, {hubBox(8),8,"Fernbedienungen"}};
            return h;
        });
        if (a == Back || a == 5 || a == Quit) return;
        if (a < 0) continue;
        focus = a;
        if (a == 0) signalList(false, act.openFile, [&]() { folderScreen(act.openFile, act.folders); });
        else if (a == 1 && has) act.openFile(l.path, true);
        else if (a == 7) act.finder();
        else if (a == 8) act.remote();
        else if (a == 2) act.record();
        else if (a == 3) act.meter();
        else if (a == 4) subMore(act);
        else if (a == 6) signalList(true, act.openFile, [&]() { folderScreen(act.openFile, act.folders); });
        ultraChildBack = false;
    }
}
} // namespace UltraDp

// ---- S20 · WLAN start after D+. «Mehr» is the complete former WiFi list, nothing removed. ----
#include "core/wifi/wifi_common.h"
#include "modules/wifi/ap_info.h"
namespace UltraDp {
static void fileViewScreen(FS &fs, String path) {
    while (fs.exists(path) && !returnToMenu && !ultraStopping()) {
        const bool sd = &fs == (FS *)&SD;
        File f = fs.open(path, FILE_READ);
        const size_t n = f ? f.size() : 0;
        if (f) f.close();
        String low = path; low.toLowerCase();
        const bool html = low.endsWith(".html") || low.endsWith(".htm");
        const String size = n < 1024 ? String((unsigned)n) + " B" : String((unsigned)(n / 1024)) + " KB";
        const String hint = String(html ? "HTML-Vorlage" : "Datei") + " \xC2\xB7 " + size + "\n" + (sd ? "SD-Karte" : "Uhr-Speicher") + "\n" + path;
        const int a = panel(String(sd ? "SD" : "Uhr") + " \xC2\xB7 " + dirOf(path), leaf(path), html ? iCode : iFile, leaf(path), hint,
                            "\xC3\x96" "ffnen", iFile, false, true);
        if (a == 0) return;
        if (a == 1) { viewFile(fs, path); continue; }
        const More m = moreMenu(fs, path, [&]() { fileInfo(fs, path); });
        if (m == MoreGone) return;
    }
}
static std::vector<String> filesIn(FS &fs, const char *folder, bool htmlOnly) {
    std::vector<String> out;
    File d = fs.open(folder);
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f; f = d.openNextFile()) {
            if (!f.isDirectory()) {
                const String n = leaf(f.name());
                String low = n; low.toLowerCase();
                if (!n.startsWith(".") && (!htmlOnly || low.endsWith(".html") || low.endsWith(".htm"))) out.push_back(String(folder) + "/" + n);
            }
            f.close();
        }
    if (d) d.close();
    std::sort(out.begin(), out.end(), [](const String &x, const String &y) { return strcasecmp(x.c_str(), y.c_str()) < 0; });
    return out;
}
static Row fileRow(const String &path, const char *where) {
    String low = path; low.toLowerCase();
    return {low.endsWith(".html") || low.endsWith(".htm") ? iCode : iFile, leaf(path), String(where) + " \xC2\xB7 " + dirOf(path), 0};
}
static void wifiFavourites() {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<String> paths;
        std::vector<Row> rows;
        for (auto &p : favs()) if (!signalName(leaf(p)) && SD.exists(p)) { paths.push_back(p); rows.push_back({iStarOn, leaf(p), "SD \xC2\xB7 " + dirOf(p), kStar}); }
        const int a = listScreen("WLAN", "Favoriten", rows, min(focus, int(rows.size())-1));
        if (a < 0) return;
        focus = a;
        fileViewScreen(SD, paths[a]);
    }
}
static void templatesScreen(FS &fs) {
    const bool sd = &fs == (FS *)&SD;
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const std::vector<String> paths = filesIn(fs, "/PortalTemplates", true);
        std::vector<Row> rows;
        for (auto &p : paths) rows.push_back(fileRow(p, sd ? "SD" : "Uhr"));
        if (sd) rows.push_back({iFolder, "Auf der Uhr", "/PortalTemplates", 0});
        rows.push_back({iFolder, "Andere Ordner", sd ? "SD-Karte" : "Uhr-Speicher", 0});
        const int a = listScreen(String(sd ? "SD" : "Uhr") + " \xC2\xB7 /PortalTemplates", "HTML-Vorlagen", rows, focus);
        if (a < 0) return;
        focus = a;
        if (a < (int)paths.size()) fileViewScreen(fs, paths[a]);
        else if (sd && a == (int)paths.size()) templatesScreen(LittleFS);
        else { rawOn(false); loopSD(fs, false, "*", "/"); }
    }
}
static void wifiFiles() {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        const bool there = SD.exists("/WiFi");
        const std::vector<String> paths = there ? filesIn(SD, "/WiFi", false) : std::vector<String>();
        std::vector<Row> rows;
        for (auto &p : paths) rows.push_back(fileRow(p, "SD"));
        if (!there) rows.push_back({iFolder, "Ordner anlegen", "SD \xC2\xB7 /WiFi", 0});
        rows.push_back({iCode, "HTML-Vorlagen", "/PortalTemplates", 0});
        rows.push_back({iFolder, "Andere Ordner", "SD-Karte", 0});
        const int a = listScreen("SD \xC2\xB7 /WiFi", "Dateien", rows, focus, true);
        if (a == -1) return;
        if (a == -2) { wifiFavourites(); continue; }
        focus = a;
        if (a < (int)paths.size()) fileViewScreen(SD, paths[a]);
        else if (rows[a].title == "Ordner anlegen") { if (!SD.mkdir("/WiFi")) displayError("Ordner nicht anlegbar", true); }
        else if (rows[a].title == "HTML-Vorlagen") templatesScreen(SD);
        else { rawOn(false); loopSD(SD, false, "*", "/"); }
    }
}
static void hotspotToggle() {
    rawOn(false);
    if (WiFi.AP.started()) wifiDisconnect();
    else { wifiConnectMenu(WIFI_AP); displayInfo("pwd: " + bruceConfig.wifiAp.pwd, true); }
}
static void statusScreen() {
    const bool on = WiFi.isConnected(), ap = WiFi.AP.started();
    int a;
    if (on) {
        const String result = piStatus();
        if (ultraStopping()) return;
        a = panel("WLAN", "Netzwerkstatus", 0, WiFi.SSID(), "Verbunden \xC2\xB7 " + String((int)WiFi.RSSI()) + " dBm\n" + result, "Netz wechseln", iWifi, false);
    } else if (ap) a = panel("WLAN", "Netzwerkstatus", 0, "Hotspot aktiv", "Kein Heimnetz verbunden.", "Hotspot ausschalten", iRadio, false);
    else a = panel("WLAN", "Netzwerkstatus", 0, "Keine Verbindung", "F\xC3\xBCr den Netzwerkstatus braucht die\nUhr eine Verbindung.", "Netz w\xC3\xA4hlen", iWifi, false);
    if (a != 1) return;
    rawOn(false);
    if (ap && !on) wifiDisconnect();
    else wifiConnectMenu(WIFI_STA);
}
static void placesScreen() {
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<Row> rows = {{iFolder, "WLAN-Dateien", "SD \xC2\xB7 /WiFi", 0}, {iCode, "HTML-Vorlagen", "SD \xC2\xB7 /PortalTemplates", 0},
                                 {iCode, "HTML-Vorlagen", "Uhr \xC2\xB7 /PortalTemplates", 0}, {iFolder, "Andere Ordner", "SD-Karte", 0}};
        const int a = listScreen("WLAN", "Speicherorte", rows, focus);
        if (a < 0) return;
        focus = a;
        if (a == 0) wifiFiles();
        else if (a == 1) templatesScreen(SD);
        else if (a == 2) templatesScreen(LittleFS);
        else { rawOn(false); loopSD(SD, false, "*", "/"); }
    }
}
} // namespace UltraDp
void ultraWifiLabels(std::vector<Option> &o) {   // S21: also WifiMenu.cpp (configMenu)
    for (auto &x : o) x.label = UltraGroups::wifiLabel(x.label.c_str());
}
#include "ultra_motion.inc"
#include "ultra_motion_sense.inc"
namespace UltraDp {
// N9: the list has to be built again after a tool; 1 = come back to «Mehr», 2 = straight to the tool list.
static int moreAgain = 0;
static void wifiMore(std::vector<Option> &all) {
    int focus = moreAgain ? 4 : -1;
    bool tools = moreAgain == 2;
    moreAgain = 0;
    while (!returnToMenu && !ultraStopping()) {
        const bool autoOn = bruceConfig.wifiAtStartup;
        std::vector<Row> rows = {
            {iWifi, WiFi.isConnected() ? "Netz wechseln" : "Netz w\xC3\xA4hlen", WiFi.isConnected() ? WiFi.SSID() : String("Gespeicherte Netze"), 0},
            {iRadio, "Hotspot", WiFi.AP.started() ? "Ein" : "Aus", 0},
            {iGear, "Automatisch verbinden", autoOn ? "Ein" : "Aus", 0, iPower},
            {iFolder, "Speicherorte", "SD-Karte und Uhr", 0},
            {iMore, "Alle WLAN-Werkzeuge", "Bisherige Liste", 0}};
        const int a = tools ? 4 : listScreen("WLAN", "WLAN \xC2\xB7 Mehr", rows, focus);
        tools = false;
        if (a < 0) return;
        focus = a;
        if (a == 0) { rawOn(false); wifiConnectMenu(WIFI_STA); }
        else if (a == 1) hotspotToggle();
        else if (a == 2) bruceConfig.setWifiAtStartup(autoOn ? 0 : 1);
        else if (a == 3) placesScreen();
        else {
            rawOn(false);
            std::vector<Option> list = all;   // nested menus rewrite the global list
            ultraWifiLabels(list);
            moreAgain = loopOptions(list, MENU_TYPE_SUBMENU, "WLAN-Werkzeuge") >= 0 ? 2 : 1;
            return;   // connection state may have changed: build the list again
        }
    }
}
static Box wlanBox(int i) { // 0 connection, 1 files, 2 templates, 3 status
    const int top = wide() ? 72 : 80, gap = wide() ? 8 : 9, h1 = wide() ? 84 : 108, h2 = wide() ? 84 : 108;
    const int w = sw() - 48, half = (w - gap) / 2;
    if (i == 0) return {24, top, w, h1};
    if (i == 3 || i==7) return {24+(i==7?half+gap:0), top + h1 + h2 + 2 * gap, half, (wide() ? 266 : 338) - h1 - h2 - 2 * gap};
    return {24 + (i == 2 ? half + gap : 0), top + h1 + gap, half, h2};
}
// true = show again (connection state may have changed), false = leave the WLAN module
static bool wifiHub(std::vector<Option> &all, int &focus) {
    if (moreAgain) { focus = 4; wifiMore(all); ultraChildBack = false; return true; }
    const bool ap = WiFi.AP.started(), on = WiFi.isConnected();
    const String top = ap ? String("Hotspot aktiv") : on ? WiFi.SSID() : String("WLAN verbinden");
    const String sub = ap ? "Details und Ausschalten" : on ? "Verbunden \xC2\xB7 Details" : "Netz ausw\xC3\xA4hlen";
    const String state = on ? "Netz und Pi-hole" : ap ? "Hotspot aktiv" : "WLAN nicht verbunden";
    const int a = choose("WLAN", [&](int pressed) {
        head("Module", "WLAN", 140);
        headAction(headRight(140), iStarOn, "Favoriten", kStar);
        Box b = wlanBox(0);
        const bool live = on || ap;   // design: connected card dark with white frame
        box(b, live ? pal().active : pal().accent);
        if (live || pressed == 0 || focus == 0) outline(b, kWhite, 24);
        icon(ap ? iRadio : iWifi, b.x + 38, b.y + b.h / 2, 34, live ? pal().accent : kDark);
        txt(top, b.x + 72, b.y + b.h / 2 - 13, F_ACT, live ? pal().accent : kDark, b.w - 110);
        txt(sub, b.x + 72, b.y + b.h / 2 + 18, F_SUB, live ? kWhite : kDark, b.w - 110);
        icon(iNext, b.x + b.w - 28, b.y + b.h / 2, 20, live ? pal().accent : kDark);
        auto tile = [&](int i) {
            const Box t = wlanBox(i);
            box(t, pressed == i ? pal().active : pal().surface);
            if (focus == i) outline(t, pal().accent, 24);
            return t;
        };
        const char *names[] = {"Dateien", "HTML-Vorlagen"};
        for (int i = 1; i <= 2; ++i) {
            const Box t = tile(i);
            icon(i == 1 ? iFolder : iCode, t.x + t.w / 2, t.y + t.h / 2 - 16, 32, i == 1 ? pal().accent : pal().secondary);
            centred(names[i - 1], t.x + t.w / 2, t.y + t.h / 2 + 24, F_TILE, kWhite, t.w - 10);
        }
        for(int i:{3,7}){
            Box t=tile(i);
            icon(i==3?iMeter:iRadio,t.x+t.w/2,t.y+t.h/2-16,28,pal().accent);
            centred(i==3?"Netzwerkstatus":"Bewegung",t.x+t.w/2,t.y+t.h/2+18,F_ROW,kWhite,t.w-8);
        }
        footItem(footBox(0, 2), iBack, "Zur\xC3\xBC" "ck", pressed == 5);
        footItem(footBox(1, 2), iMore, "Mehr", pressed == 4);
    }, [&]() {
        std::vector<Hit> h = {{wlanBox(0), 0, "Verbindung"}, {wlanBox(1), 1, "Dateien"}, {wlanBox(2), 2, "HTML-Vorlagen"},
                              {wlanBox(7),7,"Bewegung"},{wlanBox(3), 3, "Netzwerkstatus"}, {footBox(1, 2), 4, "Mehr"}, {footBox(0, 2), 5, "Zur\xC3\xBC" "ck"}, {headRight(140), 6, "Favoriten"}};
        return h;
    });
    if (a == Back || a == 5 || a == Quit) return false;
    if (a < 0) return true;
    focus = a;
    if (a == 0) {
        if (!ap && !on) wifiConnectMenu(WIFI_STA);
        else {
            std::vector<Option> o;
            if (on) o.push_back({"Netzwerkdetails", displayAPInfo});
            if (on) o.push_back({"Netz wechseln", []() { wifiConnectMenu(WIFI_STA); }});
            o.push_back({ap ? "Hotspot ausschalten" : "WLAN trennen", wifiDisconnect});
            o.push_back({"Zur\303\274ck", []() {}});
            loopOptions(o, MENU_TYPE_SUBMENU, "Verbindung");
        }
    } else if (a == 1) wifiFiles();
    else if (a == 2) templatesScreen(SD);
    else if (a == 3) statusScreen();
    else if(a==7) motionScreen();
    else if (a == 4) wifiMore(all);
    else if (a == 6) wifiFavourites();
    ultraChildBack = false;
    return true;
}
} // namespace UltraDp
bool ultraWifiHub(std::vector<Option> &all) {
    static int focus = -1;
    const bool again = UltraDp::wifiHub(all, focus) && !(returnToMenu && ultraUnwind()) && !ultraStopping();
    if (!again) { UltraDp::moreAgain = 0; UltraOv::end(); ultraHideMenu(); focus = -1; }
    return again;
}
