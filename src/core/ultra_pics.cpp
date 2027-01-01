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
void ultraToolColor(); // display.cpp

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
    const char *name = start ? s.start : s.back;
    if (strcmp(name, "*")) return name;
    const auto &p = SparkUI::themes[s.theme];
    // E5: Szenen Horizont/Orbit/Flux/Nova je Thema und Ausrichtung (/LiriSpark/zifferblatt/<stil>_<thema>_<hoch|quer>.jpg).
    // Fehlt die Datei -> Zeit auf Schwarz, Wahl bleibt (kein Rueckgriff auf das Hochbild).
    if (!start && s.face > SparkUI::Lirifee && s.face < SparkUI::Faces) {
        static const char *const styles[] = {"", "horizon", "orbit", "flux", "nova"};
        static char scene[48];
        char theme[16];
        size_t i = 0;
        for (; p.name[i] && i < sizeof(theme) - 1; ++i) theme[i] = (char)tolower((unsigned char)p.name[i]);
        theme[i] = 0;
        snprintf(scene, sizeof(scene), "%s_%s_%s.jpg", styles[s.face], theme, landscape ? "quer" : "hoch");
        return scene;
    }
    return landscape ? p.landscape : p.portrait;
}
const char *selectedName(bool start) {
    return art(SparkUI::current(), start, tftWidth > tftHeight + TOUCH_FOOTER_HEIGHT);
}
bool storeName(bool start, const String &v) {
    auto s = SparkUI::current();
    strlcpy(start ? s.start : s.back, v.c_str(), sizeof(s.back));
    return SparkUI::save(s);
}
// Reads and decodes a picture file (SD or LittleFS). Never touches the file.
UltraPics::Image loadFs(FS &fs, const String &path, int maxW, int maxH) {
    UltraPics::Image r;
    if (&fs == &SD && !sdcardMounted) { r.err = "SD fehlt"; return r; }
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
// Picture folder with viewer (22.12.): tap opens the picture; hold in it =
// use as dial / start picture, info, delete. "Andere Ordner" lists the SD root.
void browsePictures(const char *dir) {
    if (!setupSdCard()) { displayError("SD fehlt", true); return; }
    LoopSdCtx ctx;
    ctx.floor = dir; // Back in the picture folder returns to the caller
    ctx.othersRow = true;
    ctx.viewer = true;
    loopSD(SD, true, "JPG|JPEG", dir, false, &ctx);
}
} // namespace

namespace SparkUI {
// Old liri15 keys -> V1 record (as liri16 did). fresh = nothing stored at all.
static SettingsV1 readLegacy(Preferences &p, bool &fresh) {
    SettingsV1 s;
    String start = p.getString("startPic", ""), facePic = p.getString("facePic", "");
    fresh = !p.isKey("dialRGB") && !p.isKey("face") && !start.length() && !facePic.length();
    int colors = p.getInt("dialRGB", 0);
    s.minutes = p.getInt("face", 0) == 1;
    for (int i = 1; i < 5; ++i) {
        if (start == facePic && (start == themes[i].portrait || start == themes[i].landscape)) {
            SettingsV1 t;
            t.theme = t.menu = i;
            for (auto &d : t.dial) d = Auto;
            t.dial[1] = 0;
            t.start[0] = t.face[0] = '*';
            return t;
        }
    }
    if (UltraPics::safeName(start.c_str())) strlcpy(s.start, start.c_str(), sizeof(s.start));
    if (UltraPics::safeName(facePic.c_str())) strlcpy(s.face, facePic.c_str(), sizeof(s.face));
    if ((colors >> 20) == 0x5a)
        for (int i = 4; i >= 0; --i) { s.dial[i] = colors & 15; colors >>= 4; }
    return s;
}
static const char *origin = "neu";
static bool needWrite = false, ramOnlyFlag = false;
static Settings readSettings() {
    Preferences p;
    needWrite = false;
    if (!p.begin("ultra-ui", true)) { origin = "nvs fehlt"; return preset(Ion); }
    Settings s;
    if (p.isKey("sparkUI2") && p.getBytesLength("sparkUI2") == sizeof(s) &&
        p.getBytes("sparkUI2", &s, sizeof(s)) == sizeof(s) && valid(s)) {
        p.end();
        origin = "sparkUI2";
        return s;
    }
    const bool broken2 = p.isKey("sparkUI2");
    SettingsV1 v;
    bool fresh = false;
    if (p.isKey("sparkUI1") && p.getBytesLength("sparkUI1") == sizeof(v) &&
        p.getBytes("sparkUI1", &v, sizeof(v)) == sizeof(v) && validV1(v)) {
        origin = broken2 ? "sparkUI1 (sparkUI2 defekt)" : "sparkUI1";
    } else {
        v = readLegacy(p, fresh);
        origin = fresh ? "neu" : "liri15";
    }
    p.end();
    if (fresh) return preset(Ion);
    needWrite = true; // idempotent: a failed write migrates again on the next start
    return migrate(v);
}
static bool writeSettings(Settings s) {
    seal(s);
    if (!valid(s)) return false;
    Preferences p;
    if (!p.begin("ultra-ui", false)) return false;
    const bool ok = p.putBytes("sparkUI2", &s, sizeof(s)) == sizeof(s);
    p.end();
    return ok;
}
static Palette menuCache = themes[Ion];
static Settings &live() {
    static Settings s = [] {
        Settings r = readSettings();
        if (needWrite) {
            ramOnlyFlag = !writeSettings(r);
            Serial.printf("[Design] migriert aus %s -> sparkUI2 %s\n", origin, ramOnlyFlag ? "NUR RAM (Schreibfehler)" : "gespeichert");
        }
        menuCache = menuPalette(r);
        return r;
    }();
    return s;
}
const Settings &current() { return live(); }
const Palette &menu() { live(); return menuCache; }
bool ramOnly() { live(); return ramOnlyFlag; }
bool save(const Settings &in) {
    Settings s = in;
    seal(s);
    if (!writeSettings(s)) { displayError("Speicherfehler", true); return false; }
    live() = s;
    menuCache = menuPalette(s);
    ramOnlyFlag = false;
    ::ultraToolColor();
    return true;
}
bool apply(uint8_t id) {
    if (!id || id >= Count || ultraStopping()) return false;
    if (!setupSdCard()) { displayError("SD fehlt", true); return false; }
    const Settings next = preset(id, current().face, current().dim);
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
// E5: decoded face pixels when they cover the whole screen (else the caller paints black).
const uint16_t *ultraPicFacePixels(int w, int h) { return face.px && face.w == w && face.h == h ? face.px : nullptr; }
void *ultraPsAlloc(size_t n) { return psAlloc(n); }
void ultraPsFree(void *p) { psFree(p); }
// Inside the display lock: background black, picture centred on top.
void ultraPicFaceDraw(int w, int h) {
    if (!face.px) return;
    tft.fillScreen(TFT_BLACK);
    push(face, w, h);
}
// E4: value of a picture row: Thema / Liri|Farbe / file name.
static String picValue(bool start) {
    const char *n = start ? SparkUI::current().start : SparkUI::current().back;
    if (!strcmp(n, "*")) return "Thema";
    if (!*n) return start ? "Liri" : "Farbe";
    return n;
}
String ultraPicStartLabel() { return "Startbild: " + picValue(true); }
String ultraPicFaceLabel() { return "Hintergrund: " + picValue(false); }
static int picMode(bool start) {
    const char *n = start ? SparkUI::current().start : SparkUI::current().back;
    return !strcmp(n, "*") ? 0 : !*n ? 1 : 2;
}

void ultraPicMenuStart() {
    const int mode = picMode(true);
    std::vector<Option> v = {{"Thema", []() {}, mode == 0}, {"Liri (eingebaut)", []() {}, mode == 1},
                             {"Eigenes Bild von SD", []() {}, mode == 2}};
    const int pick = loopOptions(v, MENU_TYPE_SUBMENU, "Startbild", mode);
    if (pick == 0) { storeName(true, "*"); return; }
    if (pick == 1) { storeName(true, ""); return; }
    if (pick == 2) browsePictures(kStartDir);
}

void ultraPicMenuFace() {
    const int mode = picMode(false);
    std::vector<Option> v = {{"Thema", []() {}, mode == 0}, {"Farbe", []() {}, mode == 1},
                             {"Eigenes Bild von SD", []() {}, mode == 2}};
    const int pick = loopOptions(v, MENU_TYPE_SUBMENU, "Hintergrund", mode);
    if (pick == 0 || pick == 1) {
        // The dial loads the new picture once (outside the display lock); missing -> colour.
        if (storeName(false, pick ? "" : "*")) faceRelease(), faceName = "";
        return;
    }
    if (pick == 2) browsePictures(kFaceDir);
}
#include "ultra_overlay.inc"
#include "ultra_sheet.inc"
#include "ultra_photo.inc"
#include "ultra_remote.inc"
#include "ultra_viewer.inc"
#include "ultra_media.inc"
#include "ultra_video.inc"
// E4 · Design › Bilder: start picture, dial background, standard pictures.
void ultraPictures() {
    int index = 0;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<Option> rows = {{ultraPicStartLabel(), ultraPicMenuStart},
                                    {ultraPicFaceLabel(), ultraPicMenuFace},
                                    {"Standardbilder laden", ultraStdMenu}};
        index = loopOptions(rows, MENU_TYPE_SUBMENU, "Bilder", index);
        if (index < 0) break;
    }
}
// USB test hook ("nav pic:start=<name>", "nav pic:face=<name>", "nav pic:clear"):
// checks the file like the menu, then updates the stored record (sparkUI2). Takes
// effect after the next restart, so the dial cache is never touched from this task.
void ultraPicUsb(const String &arg) {
    if (arg == "clear") {
        auto s = SparkUI::current();
        s.start[0] = s.back[0] = 0;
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
    auto s = SparkUI::current();
    strlcpy(start ? s.start : s.back, name.c_str(), sizeof(s.back));
    const bool ok = SparkUI::writeSettings(s);
    Serial.printf("[Pics] usb %s %s %dx%d %s\n", what.c_str(), name.c_str(), w, h, ok ? "stored" : "store failed");
}
#endif

#if __has_include(<ultra_ui.h>)
// E4 USB test hook: "nav design?" prints the live record (+ sparkUI1 if present),
// "nav design!<192 hex>" stores a complete sparkUI2 record (checked, CRC). Takes effect
// after the next restart. Used to keep and restore the user's own design around tests.
void ultraDesignUsb(const String &arg) {
    using namespace SparkUI;
    auto hex = [](const void *d, size_t n) {
        String r;
        char b[3];
        for (size_t i = 0; i < n; ++i) { snprintf(b, sizeof b, "%02x", ((const uint8_t *)d)[i]); r += b; }
        return r;
    };
    if (arg.startsWith("?")) {
        const Settings &s = current();
        Serial.printf("[Design] von=%s ramOnly=%d theme=%u %s face=%u dim=%u farben=%u,%u,%u,%u,%u menu=%u start='%s' back='%s'\n",
                      origin, ramOnly(), s.theme, themes[s.theme].name, s.face, s.dim, s.dial.id[0], s.dial.id[1],
                      s.dial.id[2], s.dial.id[3], s.dial.id[4], s.menuColor, s.start, s.back);
        Serial.printf("[Design] live=%s\n", hex(&s, sizeof s).c_str());
        Preferences p;
        if (p.begin("ultra-ui", true)) {
            uint8_t b[96];
            for (const char *k : {"sparkUI2", "sparkUI1"}) {
                const size_t n = p.isKey(k) ? p.getBytesLength(k) : 0;
                if (n && n <= sizeof b && p.getBytes(k, b, n) == n) Serial.printf("[Design] %s=%s\n", k, hex(b, n).c_str());
                else Serial.printf("[Design] %s fehlt\n", k);
            }
            p.end();
        }
        return;
    }
    if (arg.startsWith("!") && arg.length() == 1 + 2 * sizeof(Settings)) {
        Settings s;
        auto *b = (uint8_t *)&s;
        for (size_t i = 0; i < sizeof s; ++i) b[i] = strtoul(arg.substring(1 + 2 * i, 3 + 2 * i).c_str(), nullptr, 16);
        const bool ok = valid(s) && writeSettings(s);
        Serial.printf("[Design] usb store %s (ab Neustart)\n", ok ? "ok" : "abgelehnt");
        return;
    }
    Serial.println("[Design] use design? | design!<192 hex>");
}
#endif
