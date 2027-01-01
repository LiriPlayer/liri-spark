// Modul «Medien» (22.12.2026, Auftrag V3 von Codex, user: Go).
// Medien › Meine Medien › Bilder / Videos   (selbst hinzugefügte Dateien)
// Medien › Liri Medien  › Zifferblätter / Startbildschirme (offizielle Liri-Designs, aktive markiert)
// Included by ultra_pics.cpp after ultra_viewer.inc (uses kFaceDir/kStartDir/selectedName).
//
// Speicherorte (zentral, nur hier):
//   persönlich: /Medien/Bilder, /Medien/Videos   (neu; Liri-Updates schreiben nie dorthin)
//   Liri:       /LiriSpark/zifferblatt, /LiriSpark/start (bestehend, Aktivierung/Standardbilder unverändert)
// Each list shows only its own folder (no sub folders), so the viewer's swipe order and counter
// stay inside the chosen category. Liri designs cannot be deleted here (active designs and the
// theme scenes are needed by the dial); own pictures can.
// Ausfall: SD fehlt -> Meldung, Modul bleibt bedienbar; Ordner fehlt -> wird angelegt; leere Liste
// -> Hinweis mit Ordnername; kaputtes Bild -> Meldung im Betrachter (bleibt offen).
#include <MenuItemInterface.h>
#include <algorithm>

bool ultraViewNoDelete = false; // read by ultraViewImage(): hide «Löschen» (Liri designs)
bool ultraVideoPlay(const String &path); // ultra_video.inc
bool ultraWriteConverter(const char *path); // webInterface.cpp
void ultraRecentAdd(FS &fs, const String &path); // sd_functions.cpp

namespace UltraMedia {
const char *const kOwnPics = "/Medien/Bilder";
const char *const kOwnVideos = "/Medien/Videos";

bool isVideo(const String &name) {
    String n = name;
    n.toLowerCase();
    // .avi plays (MJPEG); the others are listed so the player can say why they do not play
    return n.endsWith(".avi") || n.endsWith(".mjpeg") || n.endsWith(".mjpg") || n.endsWith(".mp4") ||
           n.endsWith(".mov") || n.endsWith(".mkv") || n.endsWith(".webm") || n.endsWith(".m4v");
}
bool ensureDir(const char *dir) {
    if (SD.exists(dir)) return true;
    const String d(dir);
    const int slash = d.indexOf('/', 1);
    if (slash > 0 && !SD.exists(d.substring(0, slash))) SD.mkdir(d.substring(0, slash));
    return SD.mkdir(dir) || SD.exists(dir);
}
// Plain files of one folder matching the filter, sorted by name (case-insensitive).
std::vector<String> listDir(const char *dir, bool videos) {
    std::vector<String> out;
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) { if (d) d.close(); return out; }
    for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        String n = f.name();
        const bool folder = f.isDirectory();
        f.close();
        n = n.substring(n.lastIndexOf('/') + 1);
        if (folder || n.startsWith(".") || n.startsWith("~")) continue;
        if (videos ? isVideo(n) : ultraIsPicture(n)) out.push_back(n);
        if (out.size() >= 400) break; // RAM guard for huge folders
    }
    d.close();
    std::sort(out.begin(), out.end(), [](const String &a, const String &b) {
        return strcasecmp(a.c_str(), b.c_str()) < 0;
    });
    return out;
}
// Message screen in the existing list style: one info row + Zurück.
void notice(const char *title, const String &line) {
    std::vector<Option> o = {{line, []() {}}, {"Zurück", []() {}}};
    o[0].enabled = false;
    loopOptions(o, MENU_TYPE_SUBMENU, title, 1);
}
// List of one category. liri: mark the active design, no delete.
void browse(const char *title, const char *dir, bool videos, bool liri, bool start = false) {
    if (!setupSdCard()) { notice(title, "Keine SD-Karte"); return; }
    if (!liri && !ensureDir(dir)) { notice(title, "Ordner nicht anlegbar"); return; }
    if (videos) ultraWriteConverter("/Medien/Video-Umwandler.html"); // for the card in a PC
    int index = -1; // first time: Liri lists stand on the active design
    while (!returnToMenu && !ultraStopping()) {
        std::vector<String> names = listDir(dir, videos);
        if (names.empty()) {
            notice(title, String(videos ? "Keine Videos in " : "Keine Bilder in ") + dir);
            return;
        }
        const String active = liri ? String(selectedName(start)) : String();
        std::vector<Option> rows;
        rows.reserve(names.size());
        for (auto &n : names) {
            const bool on = liri && active.length() && n.equalsIgnoreCase(active);
            rows.push_back({on ? n + " · Aktiv" : n, []() {}, on});
            if (on && index < 0) index = (int)rows.size() - 1;
        }
        if (index < 0) index = 0;
        if (index >= (int)rows.size()) index = (int)rows.size() - 1;
        index = loopOptions(rows, MENU_TYPE_SUBMENU, title, index);
        if (index < 0 || index >= (int)names.size() || returnToMenu || ultraStopping()) break;
        const String path = String(dir) + "/" + names[index];
        if (videos) {
            ultraRecentAdd(SD, path);
            ultraVideoPlay(path);
            continue;
        }
        std::vector<String> paths;
        paths.reserve(names.size());
        for (auto &n : names) paths.push_back(String(dir) + "/" + n);
        int at = index;
        ultraViewNoDelete = liri;
        ultraViewImage(SD, paths, at);
        ultraViewNoDelete = false;
        if (at >= 0 && at < (int)paths.size()) ultraRecentAdd(SD, paths[at]);
        // Zurück-Regel: the list stands on the picture shown last.
        const String last = at >= 0 && at < (int)paths.size() ? paths[at].substring(paths[at].lastIndexOf('/') + 1) : "";
        names = listDir(dir, videos);
        index = 0;
        for (int i = 0; i < (int)names.size(); ++i)
            if (names[i] == last) { index = i; break; }
    }
}
class Menu final : public MenuItemInterface {
public:
    Menu() : MenuItemInterface("Medien") {}
    bool hasTheme() override { return false; }
    const String &themePath() override { static const String empty; return empty; }
    void drawIcon(float) override {}
    void optionsMenu() override {
        int index = 0;
        while (!returnToMenu && !ultraStopping()) {
            // S21: without the level «Meine Medien / Liri Medien» (a video opens with two taps instead of three)
            std::vector<Option> rows = {{"Bilder", []() {}}, {"Videos", []() {}}, {"Zifferbl\xC3\xA4tter", []() {}}, {"Startbilder", []() {}}};
            ultraChildBack = false;
            index = loopOptions(rows, MENU_TYPE_SUBMENU, "Medien", index);
            if (index < 0 || returnToMenu) break;
            if (index == 0) browse("Meine Bilder", kOwnPics, false, false);
            else if (index == 1) browse("Videos", kOwnVideos, true, false);
            else if (index == 2) browse("Zifferbl\xC3\xA4tter", kFaceDir, false, true, false);
            else browse("Startbilder", kStartDir, false, true, true);
        }
    }
};
} // namespace UltraMedia

MenuItemInterface &ultraMediaMenu() {
    static UltraMedia::Menu menu;
    return menu;
}
