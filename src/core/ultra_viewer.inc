// Picture viewer, included by ultra_pics.cpp (uses load/push/face cache of its anonymous namespace).
// Files > picture > View Image opens it full screen. Close: top-right corner or BOOT short.
// Hold in the picture: Als Zifferblatt, Als Startbild, Infos, Löschen, Zurück.
// A picture outside /LiriSpark/zifferblatt resp. /start is copied there on use (the setting
// stores only the file name). Any failure keeps the old choice and the original file.
#include "ultra_menu_state.h"

extern volatile uint32_t ultraTapSeq, ultraHeldTapSeq;
extern volatile int ultraTapX, ultraTapY;
extern volatile bool ultraSwipeEnabled;
extern bool ultraMenuRest();
bool watchDeleteFile(FS &fs, const String &path); // sd_functions.cpp

namespace {
constexpr int kCloseZone = 80; // top-right square that closes the viewer (sign: design open)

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
    const String name = path.substring(path.lastIndexOf('/') + 1);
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
    if (start) {
        if (!storeName(true, name)) return false;
        Serial.printf("[View] use start %s\n", name.c_str());
        displaySuccess("Startbild gesetzt", true);
        return true;
    }
    faceRelease(); // never keep two dial pictures
    if (!storeName(false, name)) { faceTried = false; return false; }
    face = img;
    img = UltraPics::Image();
    faceName = name;
    faceTried = true;
    Serial.printf("[View] use face %s %dx%d\n", name.c_str(), face.w, face.h);
    displaySuccess("Zifferblatt gesetzt", true);
    return true;
}
void showPicInfo(FS &fs, const String &path, const UltraPics::Image &img) {
    File f = fs.open(path, FILE_READ);
    if (!f) { displayError("Datei fehlt", true); return; }
    const size_t size = f.size();
    time_t when = f.getLastWrite();
    f.close();
    const int slash = path.lastIndexOf('/');
    char date[24] = "-";
    struct tm t;
    if (when > 0 && localtime_r(&when, &t)) strftime(date, sizeof(date), "%d.%m.%Y %H:%M", &t);
    drawMainBorderWithTitle("Infos");
    padprintln("");
    padprintln("Name: " + path.substring(slash + 1));
    padprintln("Ordner: " + (slash > 0 ? path.substring(0, slash) : String("/")));
    padprintf("Grösse: %.1f kB\n", size / 1024.0f);
    if (img.px) padprintf("Pixel: %d x %d\n", img.w, img.h);
    else padprintln(String("Pixel: ") + (img.err ? img.err : "-"));
    padprintln(String("Datum: ") + date);
    Serial.printf("[View] info %s %u B %dx%d\n", path.c_str(), (unsigned)size, img.w, img.h);
    delay(100);
    while (!check(EscPress) && !check(SelPress) && !ultraStopping()) delay(50);
}
void viewerInput(uint32_t &seen) {
    inputLock();
    ultraSwipeEnabled = true; // direct coordinates and held taps, no heat-map Esc/Sel
    touchZoneOutsideFooterEnabled = false;
    touchPoint.Clear();
    EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
    forceMenuOption = -1;
    seen = ultraTapSeq;
    inputUnlock();
}
} // namespace

bool ultraIsPicture(const String &name) {
    String n = name;
    n.toLowerCase();
    return n.endsWith(".jpg") || n.endsWith(".jpeg") || n.endsWith(".png") || n.endsWith(".gif") ||
           n.endsWith(".bmp");
}

// 0 = closed, 1 = picture used (dial/start), 2 = file deleted.
int ultraViewImage(FS &fs, const String &path) {
    const String name = path.substring(path.lastIndexOf('/') + 1);
    const int W = tftWidth, H = tftHeight + TOUCH_FOOTER_HEIGHT;
    UltraPics::Image img = loadFs(fs, path, UltraPics::kMaxSide, UltraPics::kMaxSide);
    struct Release {
        UltraPics::Image &i;
        ~Release() { if (i.px) psFree(i.px); }
    } release{img};
    Serial.printf("[View] open %s %s %dx%d\n", path.c_str(), img.px ? "ok" : img.err, img.w, img.h);
    String lower = name;
    lower.toLowerCase();
    const bool jpg = lower.endsWith(".jpg") || lower.endsWith(".jpeg");
    const bool fallback = !img.px && (!jpg || (img.err && (!strcmp(img.err, "Bild zu gross") ||
                                                           !strcmp(img.err, "Datei zu gross") ||
                                                           !strcmp(img.err, "Speicher knapp"))));
    inputLock();
    const bool swipe = ultraSwipeEnabled, zones = touchZoneOutsideFooterEnabled;
    inputUnlock();
    uint32_t seen = 0;
    viewerInput(seen);
    const std::vector<Option> snap = {{"Schliessen", []() {}}};
    int result = 0;
    const char *why = "stop"; // close reason in the log (USB tests)
    bool redraw = true;
    // Like loopOptions: only a real stop ends the viewer. returnToMenu alone may be stale
    // (every non-nav USB command sets it, serialcmds.cpp backToMenu()).
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) redraw = true;
        if (isSleeping || isScreenOff) { redraw = true; delay(25); continue; }
        if (redraw) {
            tft.fillScreen(TFT_BLACK);
            // Own decoder first (exact colours, fits 410x502); other formats/sizes: Bruce drawImg.
            // Bruce drawImg reports success even for a broken JPG (black screen): use it only for
            // other formats and for JPGs our decoder refuses by size.
            if (!img.px && (!fallback || !drawImg(fs, path, 0, 0, true, -1))) {
                displayError(img.err ? img.err : "Bild nicht lesbar", true);
                why = "error";
                break;
            }
            if (img.px) push(img, W, H);
            ultraPublish(snap, "Bild " + name, 0);
            redraw = false;
        }
        bool close = false, menu = false;
        inputLock();
        if (EscPress) close = true, why = "esc";
        else if (forceMenuOption == 0) close = true, why = "usb";
        if (ultraTapSeq != seen) {
            seen = ultraTapSeq;
            if (ultraHeldTapSeq == seen) menu = true;
            else if (ultraTapX >= W - kCloseZone && ultraTapY < kCloseZone) close = true, why = "x";
        }
        const bool any = close || menu || touchPoint.pressed || SelPress || NextPagePress || PrevPagePress;
        if (any) {
            touchPoint.Clear();
            EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
            forceMenuOption = -1;
        }
        inputUnlock();
        if (!any) { delay(10); continue; }
        previousMillis = millis();
        if (close) break;
        if (!menu) continue;
        std::vector<Option> rows = {{"Als Zifferblatt", []() {}}, {"Als Startbild", []() {}},
                                    {"Infos", []() {}},           {"Löschen", []() {}},
                                    {"Zurück", []() {}}};
        const int a = loopOptions(rows, MENU_TYPE_REGULAR, name.c_str());
        Serial.printf("[View] menu %d\n", a);
        if ((a == 0 || a == 1) && usePicture(fs, path, a == 1, img)) { result = 1; break; }
        if (a == 2) showPicInfo(fs, path, img);
        if (a == 3 && watchDeleteFile(fs, path)) { result = 2; break; }
        viewerInput(seen); // back to the picture (menus switch the input mode)
        redraw = true;
    }
    ultraHideMenu();
    inputLock();
    ultraSwipeEnabled = swipe;
    touchZoneOutsideFooterEnabled = zones;
    touchPoint.Clear();
    EscPress = false; NextPagePress = false; PrevPagePress = false;
    inputUnlock();
    Serial.printf("[View] close %d %s\n", result, result ? "" : why);
    return result;
}
