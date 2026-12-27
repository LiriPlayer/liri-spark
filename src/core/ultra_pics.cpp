// Liri Spark P2: start picture and dial background from SD (/LiriSpark/...).
// The built-in fairy and solid background remain available without SD.
#if __has_include(<ultra_ui.h>)
#include "ultra_pics.h"
#include "ultra_theme.h"
#include "core/display.h"
#include "core/sd_functions.h"
#include <JPEGDecoder.h>
#include <Preferences.h>
#include <SD.h>
#include <esp_heap_caps.h>
#include <globals.h>

extern bool ultraStopping();
extern void ultraStdMenu();

namespace {
const char *const kStartDir = "/LiriSpark/start";
const char *const kFaceDir = "/LiriSpark/zifferblatt";
constexpr size_t kReserve = 256 * 1024; // PSRAM that must stay free for tools

void *psAlloc(size_t n) {
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < n + kReserve) return nullptr;
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void psFree(void *p) { heap_caps_free(p); }

const char *art(const SparkUI::Settings &s, bool start, bool landscape) {
    const char *name = start ? s.start : s.face;
    if (strcmp(name, "*")) return name;
    const auto &p = SparkUI::themes[s.theme];
    return landscape ? p.landscape : p.portrait;
}
const char *selectedName(bool start) {
    return art(SparkUI::current(), start, tftWidth > tftHeight + TOUCH_FOOTER_HEIGHT);
}
bool storeName(bool start, const String &v) {
    auto s = SparkUI::current();
    strlcpy(start ? s.start : s.face, v.c_str(), sizeof(s.face));
    return SparkUI::save(s);
}
// Reads and decodes dir/name. Never touches the file.
UltraPics::Image loadFs(FS &fs, const String &path, int maxW, int maxH) {
    UltraPics::Image r;
    if (&fs == (FS *)&SD && !sdcardMounted) { r.err = "SD fehlt"; return r; }
    File f = fs.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); r.err = "Datei fehlt"; return r; }
    const size_t size = f.size();
    if (!size || size > UltraPics::kMaxFile) { f.close(); r.err = size ? "Datei zu gross" : "Datei leer"; return r; }
    uint8_t *buf = (uint8_t *)psAlloc(size);
    if (!buf) { f.close(); r.err = "Speicher knapp"; return r; }
    const size_t got = f.read(buf, size);
    f.close();
    if (got != size) { psFree(buf); r.err = "SD Lesefehler"; return r; }
    r = UltraPics::decode(JpegDec, buf, size, maxW, maxH, psAlloc, psFree);
    psFree(buf);
    return r;
}
UltraPics::Image load(const char *dir, const String &name, int maxW, int maxH) {
    return loadFs(SD, String(dir) + "/" + name, maxW, maxH);
}
void push(const UltraPics::Image &img, int w, int h) {
    const auto f = UltraPics::fit(img.w, img.h, w, h);
    const bool swap = tft.getSwapBytes();
    tft.setSwapBytes(true); // decoded pixels are native RGB565
    if (f.cw == img.w) {
        tft.pushImage(f.dstX, f.dstY, f.cw, f.ch, img.px + (size_t)f.srcY * img.w);
    } else {
        for (int y = 0; y < f.ch; ++y)
            tft.pushImage(f.dstX, f.dstY + y, f.cw, 1, img.px + (size_t)(f.srcY + y) * img.w + f.srcX);
    }
    tft.setSwapBytes(swap);
}

// Dial cache: decoded once, kept in PSRAM, freed on every change.
UltraPics::Image face;
String faceName;
bool faceTried = false;
void faceRelease() {
    if (face.px) psFree(face.px);
    face = UltraPics::Image();
    faceTried = false;
}
void faceNameLoad() {
    const char *name = selectedName(false);
    if (faceName == name) return;
    faceRelease();
    faceName = name;
}
// File picker restricted to one folder. Returns the bare file name or "".
String pickFile(const char *dir) {
    if (!setupSdCard()) { displayError("SD fehlt", true); return ""; }
    if (!SD.exists(dir)) {
        SD.mkdir("/LiriSpark");
        if (!SD.mkdir(dir)) { displayError("Ordner fehlt", true); return ""; }
    }
    const String path = loopSD(SD, true, "JPG|JPEG", dir);
    if (!path.length() || returnToMenu || ultraStopping()) return "";
    const int slash = path.lastIndexOf('/');
    const String folder = slash > 0 ? path.substring(0, slash) : String("/");
    const String name = path.substring(slash + 1);
    if (!folder.equalsIgnoreCase(dir) || !UltraPics::safeName(name.c_str())) {
        displayError(String("Nur aus ") + dir, true);
        return "";
    }
    return name;
}
} // namespace

namespace SparkUI {
static bool valid(const Settings &s) {
    if (s.theme >= Count || s.menu >= Count || s.minutes > 1) return false;
    for (auto i : s.dial.id) if (i > Auto || (i == Auto && !s.theme)) return false;
    for (const char *n : {s.start, s.face}) {
        if (n[40] || (*n && !(s.theme && !strcmp(n, "*")) && !UltraPics::safeName(n))) return false;
    }
    return true;
}
static Settings readSettings() {
    Preferences p;
    if (!p.begin("ultra-ui", true)) return preset(Ion);
    Settings s;
    if (p.isKey("sparkUI1") && p.getBytesLength("sparkUI1") == sizeof(s) &&
        p.getBytes("sparkUI1", &s, sizeof(s)) == sizeof(s) && valid(s)) {
        p.end();
        return s;
    }
    // liri15 used separate keys. A matching pair is a complete design on
    // first use. Leave unrelated custom photos and manual palettes alone.
    s = Settings{};
    String start = p.getString("startPic", ""), facePic = p.getString("facePic", "");
    const bool fresh = !p.isKey("dialRGB") && !p.isKey("face") && !start.length() && !facePic.length();
    int colors = p.getInt("dialRGB", 0);
    s.minutes = p.getInt("face", 0) == 1;
    p.end();
    if (fresh) return preset(Ion);
    for (int i = 1; i < Count; ++i) {
        if (start == facePic && (start == themes[i].portrait || start == themes[i].landscape))
            return preset(i);
    }
    if (UltraPics::safeName(start.c_str())) strlcpy(s.start, start.c_str(), sizeof(s.start));
    if (UltraPics::safeName(facePic.c_str())) strlcpy(s.face, facePic.c_str(), sizeof(s.face));
    if ((colors >> 20) == 0x5a)
        for (int i = 4; i >= 0; --i) { s.dial.id[i] = colors & 15; colors >>= 4; }
    return s;
}
static Settings &live() {
    static Settings s = readSettings();
    return s;
}
const Settings &current() { return live(); }
static bool writeSettings(const Settings &s) {
    if (!valid(s)) return false;
    Preferences p;
    if (!p.begin("ultra-ui", false)) return false;
    const bool ok = p.putBytes("sparkUI1", &s, sizeof(s)) == sizeof(s);
    p.end();
    return ok;
}
bool save(const Settings &s) {
    if (!writeSettings(s)) { displayError("Speicherfehler", true); return false; }
    live() = s;
    return true;
}
bool apply(uint8_t id) {
    if (!id || id >= Count || ultraStopping()) return false;
    if (!setupSdCard()) { displayError("SD fehlt", true); return false; }
    const Settings next = preset(id);
    const int w = tftWidth, h = tftHeight + TOUCH_FOOTER_HEIGHT;
    const char *name = art(next, true, w > h);
    faceRelease(); // keep only one decoded image at a time, reload old face on failure
    for (auto dir : {kStartDir, kFaceDir}) {
        auto img = load(dir, name, w, h);
        if (!img.px) { displayError(String(dir == kStartDir ? "Start: " : "Uhr: ") + img.err, true); return false; }
        if (img.w != w || img.h != h || ultraStopping()) {
            psFree(img.px);
            if (!ultraStopping()) displayError("Bildgrösse falsch", true);
            return false;
        }
        if (dir == kStartDir) { psFree(img.px); continue; }
        if (!save(next)) { psFree(img.px); return false; }
        faceName = name;
        face = img;
        faceTried = true;
    }
    return true;
}
} // namespace SparkUI

bool ultraPicStart(int w, int h) {
    const String name = art(SparkUI::current(), true, w > h);
    if (!name.length()) return false;
    const uint32_t t0 = millis();
    UltraPics::Image img = load(kStartDir, name, UltraPics::kMaxSide, UltraPics::kMaxSide);
    if (!img.px) {
        Serial.printf("[Pics] start %s: %s, fairy\n", name.c_str(), img.err);
        return false;
    }
    tft.fillScreen(TFT_BLACK);
    push(img, w, h);
    psFree(img.px);
    Serial.printf("[Pics] start %s %dx%d %lu ms\n", name.c_str(), img.w, img.h, (unsigned long)(millis() - t0));
    return true;
}

// Called by the dial before it takes the display lock. Loads at most once per
// selection: a missing or broken file is not retried on every minute.
bool ultraPicFaceReady() {
    faceNameLoad();
    if (!faceName.length()) return false;
    if (face.px) return true;
    if (faceTried) return false;
    faceTried = true;
    const uint32_t t0 = millis();
    face = load(kFaceDir, faceName, UltraPics::kMaxSide, UltraPics::kMaxSide);
    if (!face.px) {
        Serial.printf("[Pics] face %s: %s, colour\n", faceName.c_str(), face.err);
        face = UltraPics::Image();
        return false;
    }
    Serial.printf("[Pics] face %s %dx%d %lu ms, PSRAM free %u\n", faceName.c_str(), face.w, face.h,
                  (unsigned long)(millis() - t0), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return true;
}
// Inside the display lock: background black, picture centred on top.
void ultraPicFaceDraw(int w, int h) {
    if (!face.px) return;
    tft.fillScreen(TFT_BLACK);
    push(face, w, h);
}
String ultraPicStartLabel() {
    const String n = selectedName(true);
    return n.length() ? "Startbild: " + n : String("Startbild: Liri");
}
String ultraPicFaceLabel() {
    faceNameLoad();
    return faceName.length() ? "Hintergrund: Bild" : String("Hintergrund: Farbe");
}

void ultraPicMenuStart() {
    const String cur = selectedName(true);
    std::vector<Option> v = {{"Liri (eingebaut)", []() {}, !cur.length()}, {"Bild von SD", []() {}, cur.length() > 0},
                             {"Standardbilder laden", []() {}}};
    const int pick = loopOptions(v, MENU_TYPE_SUBMENU, "Startbild", cur.length() ? 1 : 0);
    if (pick == 0) { storeName(true, ""); return; }
    if (pick == 2) { ultraStdMenu(); return; }
    if (pick != 1) return;
    const String name = pickFile(kStartDir);
    if (!name.length()) return;
    UltraPics::Image img = load(kStartDir, name, UltraPics::kMaxSide, UltraPics::kMaxSide);
    if (!img.px) { displayError(img.err, true); return; }
    psFree(img.px);
    if (storeName(true, name)) displayInfo("Startbild gespeichert", true);
}

void ultraPicMenuFace() {
    faceNameLoad();
    std::vector<Option> v = {
        {"Farbe (Themen)", []() {}, !faceName.length()}, {"Bild von SD", []() {}, faceName.length() > 0},
        {"Standardbilder laden", []() {}}
    };
    const int pick = loopOptions(v, MENU_TYPE_SUBMENU, "Hintergrund", faceName.length() ? 1 : 0);
    if (pick == 2) { ultraStdMenu(); return; }
    if (pick == 0) {
        if (storeName(false, "")) { faceRelease(); faceName = ""; }
        return;
    }
    if (pick != 1) return;
    const String name = pickFile(kFaceDir);
    if (!name.length()) return;
    faceRelease(); // free the old picture first: two at once may not fit
    UltraPics::Image img = load(kFaceDir, name, UltraPics::kMaxSide, UltraPics::kMaxSide);
    if (!img.px) {
        displayError(img.err, true);
        faceTried = false; // old selection is loaded again on the next dial
        return;
    }
    if (!storeName(false, name)) { psFree(img.px); faceTried = false; return; }
    face = img;
    faceName = name;
    faceTried = true;
    Serial.printf("[Pics] face %s %dx%d selected\n", name.c_str(), img.w, img.h);
}
// USB test hook ("nav pic:start=<name>", "nav pic:face=<name>", "nav pic:clear"):
// checks the file like the menu, then updates the stored settings. Takes effect
// after the next restart, so the dial cache is never touched from this task.
void ultraPicUsb(const String &arg) {
    if (arg == "clear") {
        auto s = SparkUI::readSettings();
        s.start[0] = s.face[0] = 0;
        const bool ok = SparkUI::writeSettings(s);
        Serial.printf("[Pics] usb clear %s\n", ok ? "ok" : "failed");
        return;
    }
    const int eq = arg.indexOf('=');
    const String what = eq > 0 ? arg.substring(0, eq) : arg;
    const String name = eq > 0 ? arg.substring(eq + 1) : String();
    const bool start = what == "start";
    if ((!start && what != "face") || !UltraPics::safeName(name.c_str())) {
        Serial.println("[Pics] usb use pic:start=<file.jpg>|pic:face=<file.jpg>|pic:clear");
        return;
    }
    const char *dir = start ? kStartDir : kFaceDir;
    UltraPics::Image img = load(dir, name, UltraPics::kMaxSide, UltraPics::kMaxSide);
    if (!img.px) { Serial.printf("[Pics] usb %s %s: %s\n", what.c_str(), name.c_str(), img.err); return; }
    const int w = img.w, h = img.h;
    psFree(img.px);
    auto s = SparkUI::readSettings();
    strlcpy(start ? s.start : s.face, name.c_str(), sizeof(s.face));
    const bool ok = SparkUI::writeSettings(s);
    Serial.printf("[Pics] usb %s %s %dx%d %s\n", what.c_str(), name.c_str(), w, h, ok ? "stored" : "store failed");
}
#endif
#include "ultra_viewer.inc"
