// Bildbetrachter (22.12.2026, user: «einmal draufklicken … öffnet sich das Bild … oben rechts
// schliessen oder mit Zurück … gedrückt halten im Bild → als Zifferblatt / Startbild, Infos»).
// Included by ultra_pics.cpp (uses load/push/face cache of its anonymous namespace).
// Tap in a file list opens the picture full screen. Close: top-right field or BOOT short.
// Hold in the picture: tiles Als Zifferblatt · Als Startbild · Infos · Löschen, below Zurück.
// X closes only while it is visible (S13); a tap on the hidden X shows it first.
// G1 (26.12.2026, user: «bei der Vorschau kann ich es nicht zoomen»): two fingers zoom like in the crop
// screen. While zoomed one finger moves the picture, double-tap = whole picture, then swiping turns pages
// again. The zoom starts at once with the small copy; when the fingers rest, the photo is read again in up
// to 1.7 MP. No memory / not readable: the zoom stays on the small copy.
// A picture outside /LiriSpark/zifferblatt resp. /start is copied there on use (the setting
// stores only the file name). Any failure keeps the old choice and the original file.
#include "ultra_menu_state.h"
#include "ultra_menu_ui.h"

extern volatile uint32_t ultraTapSeq, ultraHeldTapSeq;
extern volatile int ultraTapX, ultraTapY;
extern volatile bool ultraSwipeEnabled;
extern volatile bool ultraSwipeVertical; // axis of the last swipe (interface.cpp)
extern bool ultraMenuRest();
bool watchDeleteFile(FS &fs, const String &path); // sd_functions.cpp
extern bool ultraViewNoDelete; // ultra_media.inc: Liri designs cannot be deleted from the viewer

namespace {
// 24.12.2026 N1: X oben rechts + Zähler «3 / 12» oben links, gemalt von ultra_overlay.inc (vorher
// unter der runden Panel-Ecke versteckt), nach 4 s ausblenden, Tippen zeigt sie wieder.
constexpr uint32_t kHintMs = 4000;

bool ensurePicDir(const char *dir) {
    if (SD.exists(dir)) return true;
    if (!SD.exists("/LiriSpark")) SD.mkdir("/LiriSpark");
    return SD.mkdir(dir) || SD.exists(dir);
}
// Copies via a temp file: the target is only replaced after a complete copy.
bool copyPicToSd(FS &fs, const String &from, const String &to) {
    const String tmp = to.substring(0, to.lastIndexOf('/')) + "/~liri.tmp";
    File in = fs.open(from, FILE_READ);
    if (!in || in.isDirectory()) { if (in) in.close(); return false; }
    const size_t size = in.size();
    SD.remove(tmp);
    File out = SD.open(tmp, FILE_WRITE);
    uint8_t *buf = (uint8_t *)malloc(4096);
    bool ok = out && buf;
    size_t done = 0;
    while (ok && done < size) {
        const size_t n = in.read(buf, 4096);
        if (!n || out.write(buf, n) != n) ok = false;
        done += n;
    }
    free(buf);
    in.close();
    if (out) out.close();
    if (ok) {
        File chk = SD.open(tmp, FILE_READ);
        ok = chk && chk.size() == size;
        if (chk) chk.close();
    }
    if (ok && SD.exists(to)) ok = SD.remove(to);
    if (ok) ok = SD.rename(tmp, to);
    if (!ok) SD.remove(tmp);
    return ok;
}
// start = start picture, else dial background. On success a dial picture moves into the cache.
bool usePicture(FS &fs, const String &path, bool start, UltraPics::Image &img) {
    if (!img.px) { displayError(img.err ? img.err : "Bild nicht nutzbar", true); return false; }
    const char *dir = start ? kStartDir : kFaceDir;
    String name = path.substring(path.lastIndexOf('/') + 1);
    // 24.12.2026 N4: own pictures get the crop screen (move, zoom, turn) and a new file in screen
    // size; Liri designs are finished pictures and are used as they are.
    const int W = tftWidth, H = tftHeight + TOUCH_FOOTER_HEIGHT;
    const bool finished = &fs == &SD && path.equalsIgnoreCase(String(dir) + "/" + name) && img.w == W && img.h == H;
    UltraPics::Image cut; // new picture in screen size (crop), empty = the file itself is used
    if (!ultraViewNoDelete && !finished) {
        if (!setupSdCard()) { displayError("SD fehlt", true); return false; }
        if (!ensurePicDir(dir)) { displayError("Ordner nicht anlegbar", true); return false; }
        String lower = name;
        lower.toLowerCase();
        UltraPhoto::Photo photo;
        if (lower.endsWith(".jpg") || lower.endsWith(".jpeg") || lower.endsWith(".png")) {
            displayInfo("Bild laden", false);
            photo = UltraPhoto::load(fs, path, 0, 0, 1700 * 1000);
        }
        if (!photo.px) { // PNG, BMP, GIF: what the viewer shows
            photo.px = (uint16_t *)psAlloc((size_t)img.w * img.h * 2);
            if (!photo.px) { displayError("Speicher knapp", true); return false; }
            memcpy(photo.px, img.px, (size_t)img.w * img.h * 2);
            photo.w = img.w; photo.h = img.h;
        }
        UltraPhoto::View view = UltraPhoto::firstView(photo, W, H);
        String saved;
        while (!saved.length()) { // S13: a failed save stays in the crop screen with the same selection
            if (!UltraPhoto::crop(photo, view, W, H, start, cut)) { UltraPhoto::release(photo); return false; }
            displayInfo("Speichern", false);
            saved = UltraPhoto::save(cut.px, W, H, dir, path);
            if (!saved.length()) { psFree(cut.px); cut = UltraPics::Image(); displayError("Speichern fehlgeschlagen", true); }
        }
        UltraPhoto::release(photo);
        name = saved;
    } else {
    if (!UltraPics::safeName(name.c_str())) { displayError("Dateiname ungültig", true); return false; }
    const String target = String(dir) + "/" + name;
    if (!(&fs == &SD && path.equalsIgnoreCase(target))) {
        if (!setupSdCard()) { displayError("SD fehlt", true); return false; }
        if (SD.exists(target)) {
            const String title = name + " ersetzen?";
            std::vector<Option> o = {{"Nein", []() {}}, {"Ja, ersetzen", []() {}}};
            if (loopOptions(o, MENU_TYPE_REGULAR, title.c_str()) != 1) return false;
            if (!start && faceName.equalsIgnoreCase(name)) faceRelease(); // file changes under the cache
        }
        if (!ensurePicDir(dir) || !copyPicToSd(fs, path, target)) {
            displayError("Kopieren fehlgeschlagen", true);
            return false;
        }
        Serial.printf("[View] copied %s -> %s\n", path.c_str(), target.c_str());
    }
    }
    if (start) {
        const bool stored = storeName(true, name);
        if (cut.px) psFree(cut.px);
        if (!stored) return false;
        Serial.printf("[View] use start %s\n", name.c_str());
        displaySuccess("Startbild gesetzt", true);
        return true;
    }
    faceRelease(); // never keep two dial pictures
    if (!storeName(false, name)) { if (cut.px) psFree(cut.px); faceTried = false; return false; }
    if (cut.px) face = cut;
    else { face = img; img = UltraPics::Image(); }
    faceName = name;
    faceTried = true;
    Serial.printf("[View] use face %s %dx%d\n", name.c_str(), face.w, face.h);
    displaySuccess("Zifferblatt gesetzt", true);
    return true;
}
void viewerInput(uint32_t &seen) {
    inputLock();
    ultraSwipeEnabled = true; // direct coordinates and held taps, no heat-map Esc/Sel
    ultraRawMode = true;      // finger points: taps, swipes and zoom are told apart in the viewer
    touchZoneOutsideFooterEnabled = false;
    touchPoint.Clear();
    EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
    forceMenuOption = -1;
    seen = ultraTapSeq;
    inputUnlock();
}
void viewerRaw(bool on) { inputLock(); ultraRawMode = on; inputUnlock(); }
} // namespace

bool ultraIsPicture(const String &name) {
    String n = name;
    n.toLowerCase();
    return n.endsWith(".jpg") || n.endsWith(".jpeg") || n.endsWith(".png") || n.endsWith(".gif") ||
           n.endsWith(".bmp");
}

// 22.12.2026 user: «nach links und rechts switchen können zum nächsten Bild, dass man sie nicht
// immer wieder schliessen muss». paths = pictures of the folder in list order, idx = shown one
// (on return: the last shown one, so the list selects it). Swipe left = next, right = previous,
// wraps around; vertical swipes are ignored. Delete shows the neighbour instead of closing.
// 0 = closed, 1 = picture used (dial/start). Deleted entries are removed from paths.
int ultraViewImage(FS &fs, std::vector<String> &paths, int &idx) {
    if (paths.empty()) return 0;
    if (idx < 0 || idx >= (int)paths.size()) idx = 0;
    const int W = tftWidth, H = tftHeight + TOUCH_FOOTER_HEIGHT;
    UltraPics::Image img{};
    struct Release {
        UltraPics::Image &i;
        ~Release() { if (i.px) psFree(i.px); }
    } release{img};
    UltraPhoto::Photo big; // same photo in more pixels, only while zoomed
    struct ReleaseBig {
        UltraPhoto::Photo &p;
        ~ReleaseBig() { UltraPhoto::release(p); }
    } releaseBig{big};
    UltraPhoto::View view;
    bool zoomed = false, bigTried = false, coarse = false;
    float least = 1; // zoom at which the photo has the size of the plain preview
    // the photo the view belongs to: large copy if there is one, else the preview picture
    auto photo = [&]() { UltraPhoto::Photo p = big; if (!p.px) { p.px = img.px; p.w = img.w; p.h = img.h; } return p; };
    auto whole = [&]() { // back to the plain preview; the large copy stays for the next zoom
        zoomed = coarse = false;
        const UltraPhoto::Photo p = photo();
        int w = 0, h = 0;
        UltraPhoto::size(p, p.rot, w, h);
        view = UltraPhoto::View{}; view.rot = p.rot; view.cx = p.w / 2.f; view.cy = p.h / 2.f;
        view.k = least = w > 0 ? (float)img.w / w : 1.f;
    };
    auto drop = [&]() { UltraPhoto::release(big); bigTried = false; whole(); };
    String path, name;
    bool fallback = false, broken = false;
    int pxW = 0, pxH = 0; // real size of the file
    auto open = [&]() {
        UltraPhoto::release(big); // room for the next photo
        if (img.px) psFree(img.px);
        img = UltraPics::Image{};
        broken = false;
        path = paths[idx];
        name = path.substring(path.lastIndexOf('/') + 1);
        String lower = name;
        lower.toLowerCase();
        fallback = !(lower.endsWith(".jpg") || lower.endsWith(".jpeg") || lower.endsWith(".png"));
        if (fallback) img.err = "Bild nicht lesbar";
        else {
            File big = fs.open(path, FILE_READ); // camera photos take 1-4 s: say so
            const bool slow = big && big.size() > (lower.endsWith(".png") ? 100 : 400) * 1024;
            if (big) big.close();
            if (slow && UltraOv::begin(W, H)) {
                if (!UltraOv::filled) UltraOv::picture(nullptr, W, H);
                UltraOv::note("Bild laden ..");
                canvasHoldFlush(0);
            }
        }
        if (!fallback) img = UltraPhoto::viewerImage(fs, path, W, H); // any size, fitted to the screen
        pxW = UltraPhoto::origW; pxH = UltraPhoto::origH;
        drop();
        Serial.printf("[View] open %d/%d %s %s %dx%d\n", idx + 1, (int)paths.size(), path.c_str(),
                      img.px ? "ok" : img.err, img.w, img.h);
    };
    open();
    inputLock();
    const bool swipe = ultraSwipeEnabled, zones = touchZoneOutsideFooterEnabled;
    inputUnlock();
    uint32_t seen = 0;
    viewerInput(seen);
    const std::vector<Option> snap = {{"Schliessen", []() {}}};
    int result = 0;
    const char *why = "stop"; // close reason in the log (USB tests)
    bool redraw = true;
    char label[24] = "";
    bool hintsOn = false;
    uint32_t hintsSince = 0;
    bool hintsWanted = true; // shown on open, after a swipe and after a tap
    // picture + (optional) X and counter as one finished frame
    auto paint = [&](bool on) {
        hintsOn = on;
        if (!UltraOv::begin(W, H)) { if (img.px) push(img, W, H); hintsSince = millis(); return; }
        if (zoomed && img.px) {
            UltraPhoto::render(photo(), view, UltraOv::s.px, W, H, !coarse);
            UltraOv::filled = true;
        } else UltraOv::picture(img.px, img.w, img.h);
        if (on) {
            snprintf(label, sizeof(label), "%d / %d", idx + 1, (int)paths.size());
            UltraOv::drawClose();
            UltraOv::drawCount(label);
        }
        UltraOv::show();
        hintsSince = millis(); // 4 s from the finished screen
    };
    // fingers (raw points, interface.cpp)
    int n = 0, sx = 0, sy = 0, x1 = 0, y1 = 0;
    uint32_t began = 0, bigDue = 0, tapMs = 0;
    int tapX = 0, tapY = 0;
    bool moved = false, multi = false;
    UltraPinch pinch;
    float mx = 0, my = 0;
    uint32_t moveMs = 0, moves = 0;
    auto forget = [&]() { UltraRawEvent e; while (ultraRawPop(e)) {} n = 0; moved = multi = false; pinch = UltraPinch{}; };
    // The zoomed section again from a larger decode of the file.
    auto sharpen = [&]() {
        bigTried = true;
        if (fallback || broken || (pxW <= img.w && pxH <= img.h) || (pxW <= img.h && pxH <= img.w)) return; // nothing more in the file
        File f = fs.open(path, FILE_READ);
        const bool slow = f && f.size() > 400 * 1024;
        if (f) f.close();
        if (slow) UltraOv::note("Bild laden ..");
        big = UltraPhoto::load(fs, path, 0, 0, 1700 * 1000);
        int bw = 0, bh = 0;
        if (big.px) UltraPhoto::size(big, big.rot, bw, bh);
        if (big.px && bw > img.w + img.w / 10) {
            UltraPhoto::Photo small; small.px = img.px; small.w = img.w; small.h = img.h;
            view = UltraPhoto::sameView(small, view, big, W, H);
            least = (float)img.w / bw;
            UltraPhoto::clampView(big, view, W, H, least);
        } else UltraPhoto::release(big); // no more detail than the preview has
        Serial.printf("[View] sharp %dx%d k=%.3f\n", big.px ? big.w : 0, big.px ? big.h : 0, view.k);
    };
    // Like loopOptions: only a real stop ends the viewer. returnToMenu alone may be stale
    // (every non-nav USB command sets it, serialcmds.cpp backToMenu()).
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) { redraw = true; coarse = false; forget(); }
        if (isSleeping || isScreenOff) { redraw = true; coarse = false; forget(); delay(25); continue; }
        if (redraw) {
            canvasHoldFlush(400); // no black intermediate frame: the panel shows the finished picture
            tft.fillScreen(TFT_BLACK);
            // JPG: own decoder. Other formats: Bruce drawImg, then taken over from the canvas, so X,
            // counter and crop work the same. A broken picture shows its error text in place and
            // swiping past it keeps working.
            if (!img.px && fallback && drawImg(fs, path, 0, 0, true, -1)) { img = UltraPhoto::grabCanvas(W, H); pxW = W; pxH = H; }
            if (!img.px) {
                if (paths.size() < 2) {
                    viewerRaw(false);
                    displayError(img.err ? img.err : "Bild nicht lesbar", true);
                    why = "error";
                    break;
                }
                displayError(img.err ? img.err : "Bild nicht lesbar", false); // existing box, no wait
                img.px = nullptr;
                UltraPics::Image box = UltraPhoto::grabCanvas(W, H); // keep the text under X and counter
                if (box.px) { const char *err = img.err; img = box; img.err = err; broken = true; }
            }
            if (!zoomed) whole(); // the picture may have come only now (PNG, BMP, GIF)
            paint(hintsWanted);
            hintsWanted = false;
            ultraPublish(snap, "Bild " + name, 0);
            redraw = false;
        }
        if (hintsOn && !n && millis() - hintsSince >= kHintMs) paint(false);
        if (zoomed && !bigTried && !n && (int32_t)(millis() - bigDue) >= 0) { sharpen(); paint(hintsOn); }
        bool close = false, menu = false, show = false;
        int step = 0;
        bool draw = false; // zoomed section changed
        UltraRawEvent ev;
        while (!close && !menu && !show && !step && ultraRawPop(ev)) {
            const int nn = ev.n, a = ev.x[0], b = ev.y[0], c = ev.x[1], d = ev.y[1];
            if (nn && !n) { sx = a; sy = b; began = ev.at; moved = false; multi = nn > 1; moveMs = moves = 0; }
            if (nn == 2 && img.px && !broken) {
                if (pinch.begins(ev.at)) { mx = (a + c) / 2.f; my = (b + d) / 2.f; }
                UltraPhoto::pinchView(photo(), view, W, H, pinch.step(hypotf(c - a, d - b), ev.at), mx, my, (a + c) / 2.f, (b + d) / 2.f, least);
                mx = (a + c) / 2.f; my = (b + d) / 2.f;
                multi = zoomed = coarse = draw = true;
            } else if (nn == 2) multi = true;
            else if (nn == 1 && n == 1 && !multi) {
                if (!moved && max(abs(a - sx), abs(b - sy)) >= (zoomed ? 10 : 38)) moved = true;
                if (moved && zoomed) {
                    const UltraPhoto::Photo p = photo();
                    float dx, dy;
                    UltraPhoto::toSource(view.rot, a - x1, b - y1, dx, dy);
                    view.cx -= dx / view.k; view.cy -= dy / view.k;
                    UltraPhoto::clampView(p, view, W, H, least);
                    coarse = draw = true;
                }
            } else if (!nn && n) {
                if (zoomed && (multi || moved)) {
                    coarse = false; draw = true;
                    bigDue = millis() + 350; // time to go on zooming before the file is read
                    Serial.printf("[View] zoom k=%.3f x%.2f c=%.0f,%.0f, %lu frames avg %lu ms, held %u\n", view.k, view.k / least, view.cx,
                                  view.cy, (unsigned long)moves, (unsigned long)(moves ? moveMs / moves : 0), pinch.held);
                    if (view.k <= least * 1.02f) whole(); // zoomed right out: swiping turns pages again
                } else if (moved) { // swipe: left = next, right = previous, vertical is ignored
                    if (abs(x1 - sx) > abs(y1 - sy)) step = x1 < sx ? 1 : -1;
                } else if (!multi) {
                    ultraHapticTick();
                    const uint32_t now = ev.at;
                    if (ev.at - began >= 640) menu = true; // 600 ms held + 30-40 ms until the release is certain
                    else if (hintsOn && UltraOv::closeHit(sx, sy)) close = true, why = "x";
                    else if (zoomed && now - tapMs < 450 && abs(sx - tapX) < 40 && abs(sy - tapY) < 40) {
                        whole(); draw = true; tapMs = 0;
                        Serial.println("[View] doubletap -> whole picture");
                    } else { show = true; tapMs = now; tapX = sx; tapY = sy; } // show X and counter again
                }
            }
            if (nn < 2) pinch.lost(ev.at);
            n = nn;
            if (nn) { x1 = a; y1 = b; }
        }
        if (draw) {
            const uint32_t t0 = millis();
            paint(false); // free view while the section changes
            if (coarse) { moveMs += millis() - t0; ++moves; }
        }
        inputLock();
        if (EscPress) close = true, why = "esc";
        else if (forceMenuOption == 0) close = true, why = "usb";
        if (!close && !menu) {
            if (NextPagePress || NextPress) step = 1;       // USB "nav nextpage"
            else if (PrevPagePress || PrevPress) step = -1; // USB "nav prevpage"
        }
        const bool any = close || menu || show || step || touchPoint.pressed || SelPress || NextPagePress || PrevPagePress ||
                         NextPress || PrevPress;
        if (any) {
            touchPoint.Clear();
            EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
            NextPress = false; PrevPress = false;
            forceMenuOption = -1;
        }
        inputUnlock();
        if (!any) { if (!draw) delay(8); continue; }
        previousMillis = millis();
        if (close) break;
        if (show && !step) {
            paint(true); // also restarts the time
            Serial.println("[View] hints");
            continue;
        }
        if (step && paths.size() > 1) {
            idx = (idx + step + (int)paths.size()) % (int)paths.size();
            Serial.printf("[View] swipe %+d\n", step);
            open();
            redraw = true;
            hintsWanted = true;
            continue;
        }
        if (!menu) continue;
        std::vector<const char *> tiles = {"Als Zifferblatt", "Als Startbild", "Infos"};
        if (!ultraViewNoDelete) tiles.push_back("Löschen"); // Liri designs: protected (Medien)
        bool leave = false;
        viewerRaw(false); // tiles, questions and messages take normal taps
        for (int a = 0; !leave && !ultraStopping();) { // every action comes back to the tile it started from
            a = ultraTiles(name, tiles, a, true);
            Serial.printf("[View] menu %d\n", a);
            if (a < 0) break;
            if (a < 2) {
                drop(); // memory for the crop screen
                if (broken) displayError("Bild nicht lesbar", true);
                else if (usePicture(fs, path, a == 1, img)) { result = 1; leave = true; }
            } else if (a == 2) {
                ultraInfoView(fs, path, broken ? String(img.err ? img.err : "-") : String(pxW) + " x " + String(pxH));
            } else if (watchDeleteFile(fs, path)) {
                paths.erase(paths.begin() + idx);
                if (paths.empty()) { idx = 0; why = "deleted"; leave = true; break; }
                if (idx >= (int)paths.size()) idx = 0; // last one gone -> wrap to the first
                open();
                break;
            }
        }
        if (leave) break;
        viewerInput(seen); // back to the picture (menus switch the input mode), zoom is kept
        forget();
        redraw = true;
        hintsWanted = true;
    }
    UltraOv::end();
    ultraHideMenu();
    inputLock();
    ultraSwipeEnabled = swipe;
    ultraRawMode = false;
    touchZoneOutsideFooterEnabled = zones;
    touchPoint.Clear();
    EscPress = false; NextPagePress = false; PrevPagePress = false; NextPress = false; PrevPress = false;
    inputUnlock();
    Serial.printf("[View] close %d %s\n", result, result ? "" : why);
    return result;
}
