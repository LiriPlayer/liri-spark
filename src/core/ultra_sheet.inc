// 24.12.2026 (S13, Codex-Vorgabe S12 §2/§6): Kachelmenü für Dateien und Bilder, Infos und Textanzeige.
// Alles in Inter, feste Masse, Titel und «Zurück» bleiben stehen, nur der Inhalt rollt.
// Included by ultra_pics.cpp after ultra_overlay.inc (gleicher Vollbild-Puffer).
// Ausfall: kein Speicher für den Puffer -> normales Listenmenü bzw. Meldung; Datei nicht lesbar oder SD
// weg -> Meldung im Textbereich, «Zurück» und die Taste gehen weiter.
extern volatile bool ultraRawMode;

namespace UltraSheet {
using UltraOv::Box;
// raw fingers for the life of a screen, no key press left over from the screen before
struct Raw {
    bool old;
    Raw() {
        inputLock();
        old = ultraRawMode;
        ultraRawMode = true;
        clear();
        forceMenuOption = -1;
        inputUnlock();
        UltraRawEvent e;
        while (ultraRawPop(e)) {}
    }
    ~Raw() {
        inputLock();
        ultraRawMode = old;
        clear();
        inputUnlock();
        ultraHideMenu();
    }
    static void clear() {
        touchPoint.Clear();
        EscPress = false; SelPress = false; NextPress = false; PrevPress = false; UpPress = false; DownPress = false;
        NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
    }
};
struct Keys { bool esc = false, ok = false; int step = 0, page = 0, pick = -1; };
Keys keys() {
    Keys k;
    inputLock();
    k.esc = EscPress; k.ok = SelPress;
    k.step = NextPress || DownPress ? 1 : (PrevPress || UpPress ? -1 : 0);
    k.page = NextPagePress ? 1 : (PrevPagePress ? -1 : 0);
    if (forceMenuOption >= 0) { k.pick = forceMenuOption; forceMenuOption = -1; }
    Raw::clear();
    inputUnlock();
    if (k.esc || k.ok || k.step || k.page || k.pick >= 0) previousMillis = millis();
    return k;
}
struct Screen { // frame buffer: borrowed from the viewer or own
    bool own, ok;
    Screen() : own(!UltraOv::s.px), ok(UltraOv::begin(tftWidth, tftHeight + TOUCH_FOOTER_HEIGHT)) {}
    ~Screen() { if (own) UltraOv::end(); }
};
Box backBox() { return {UltraOv::s.W / 2 - 88, UltraOv::s.H - 70, 176, 56}; }
// black ground, title in the middle on top, «Zurück» with the accent arrow at the bottom
void frame(const String &title) {
    using namespace UltraOv;
    const auto &p = SparkUI::menu();
    memset(s.px, 0, (size_t)s.W * s.H * 2);
    filled = true;
    const std::string t = UltraText::middle(UltraType::font(kFontTitle), title.c_str(), s.W - 128);
    { Ink ink(p.text); text(t.c_str(), (s.W - textW(t.c_str(), kFontTitle)) / 2, 42, kFontTitle); }
    const int x = s.W / 2, y = s.H - 42;
    { Ink ink(p.accent); line(x - 33, y, x - 51, y, 1); line(x - 44, y - 7, x - 51, y, 1); line(x - 51, y, x - 44, y + 7, 1); }
    { Ink ink(p.secondary); text("Zurück", x + 13 - textW("Zurück") / 2, y); }
}

Box tile(int i, int n, bool hold) {
    const bool wide = UltraOv::s.W > UltraOv::s.H;
    if (hold) {
        const int w = wide ? 223 : 176, h = wide ? 122 : 164;
        Box b{24 + (i % 2) * (wide ? 231 : 186), wide ? 78 + (i / 2) * 132 : 80 + (i / 2) * 174, w, h};
        if (i == n - 1 && !(i % 2)) b.w = UltraOv::s.W - 48; // protected Liri picture: «Infos» fills the row
        return b;
    }
    if (wide) return {24 + (i % 3) * 154, 78 + (i / 3) * 132, 146, 122};
    return {24 + (i % 2) * 186, 80 + (i / 2) * 116, 176, 106};
}

struct Row { std::string t; int font; uint16_t ink; int y; };
constexpr int kLine = 28;
Box area() { const bool w = UltraOv::s.W > UltraOv::s.H; return {32, 80, w ? 438 : 346, w ? 250 : 342}; }

// Text file read in windows: only the start offsets of the lines seen so far stay in memory.
struct TextFile {
    File f;
    size_t size = 0;
    std::vector<uint32_t> at;
    bool end = false, err = false;
    uint8_t *buf = nullptr;
    static constexpr size_t kBuf = 4608; // > 13 lines of kLineBytes
    TextFile(FS &fs, const String &path) {
        f = fs.open(path, FILE_READ);
        buf = (uint8_t *)heap_caps_malloc(kBuf, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!f || f.isDirectory() || !buf) { err = true; return; }
        size = f.size();
        uint8_t bom[3];
        const bool skip = size >= 3 && f.read(bom, 3) == 3 && bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf;
        at.push_back(skip ? 3 : 0);
        end = at[0] >= size;
    }
    ~TextFile() { if (f) f.close(); if (buf) heap_caps_free(buf); }
    // lines from «first»; also notes where the following lines start
    std::vector<std::string> lines(size_t first, int count, int width) {
        std::vector<std::string> out;
        if (err || first >= at.size() || at[first] >= size) return out;
        const size_t from = at[first], want = min(kBuf, size - from);
        if (!f.seek(from) || f.read(buf, want) != want) { err = true; return out; }
        size_t pos = 0;
        std::string t;
        for (int i = 0; i < count && pos < want; ++i) {
            const size_t used = UltraText::nextLine(UltraType::font(UltraOv::kFontRead), buf + pos, want - pos, width, t);
            if (!used) break;
            out.push_back(t);
            pos += used;
            if (from + pos >= size) end = true;
            else if (at.size() == first + i + 1) at.push_back(from + pos);
        }
        return out;
    }
    // last possible first line up to «wish»
    int clampFirst(int wish, int count, int width) {
        while (!err && !end && (int)at.size() <= wish + count) lines(at.size() - 1, count, width);
        return max(0, min(wish, (int)at.size() - count));
    }
};

// S14: small open chevron in the right margin = more content that way (hint only, no button)
void hint(bool up) {
    using namespace UltraOv;
    const auto &p = SparkUI::menu();
    const bool wide = s.W > s.H;
    const int x = wide ? 484 : 392, y = up ? 112 : (wide ? 298 : 390), d = up ? -4 : 4;
    Ink ink(luminance(p.secondary) < 0.1f ? p.text : p.secondary); // too dark on black: text colour
    line(x - 6, y - d, x, y + d, 1.5f);
    line(x, y + d, x + 6, y - d, 1.5f);
}

// Scrolling content between title and «Zurück»: either fixed rows (Infos) or a text file.
void read(const String &title, std::vector<Row> &rows, TextFile *tf) {
    const Box a = area(), back = backBox();
    const int count = (a.h - kLine) / kLine + 1;
    Raw raw;
    const std::vector<Option> snap = {{"Zurück", []() {}}};
    int first = 0, last = 0, sx = 0, sy = 0, from = 0;
    bool draw = true, drag = false;
    auto go = [&](int wish) {
        if (tf) wish = tf->clampFirst(wish, count, a.w);
        else {
            int top = 0;
            while (top + 1 < (int)rows.size() && rows.back().y - rows[top].y > a.h - kLine) ++top;
            wish = constrain(wish, 0, top);
        }
        if (wish != first || (tf && tf->err)) { first = wish; draw = true; }
    };
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) draw = true;
        if (isSleeping || isScreenOff) { draw = true; delay(25); continue; }
        if (draw) {
            const auto &p = SparkUI::menu();
            frame(title);
            bool more = false; // hidden content below
            if (tf) {
                const auto l = tf->lines(first, count, a.w);
                more = !tf->err && !l.empty() && first + l.size() < tf->at.size();
                rows.clear();
                for (size_t i = 0; i < l.size(); ++i) rows.push_back({l[i], UltraOv::kFontRead, p.text, (int)i * kLine});
                if (tf->err) { rows.clear(); rows.push_back({"Datei nicht lesbar", UltraOv::kFontRead, p.text, 0}); }
                else if (rows.empty()) rows.push_back({"Datei ist leer", UltraOv::kFontRead, p.text, 0});
            }
            const int off = tf || rows.empty() ? 0 : rows[first].y;
            if (!tf && !rows.empty()) more = rows.back().y - off > a.h - kLine;
            for (const Row &r : rows) {
                if (r.y < off || r.y - off > a.h - kLine) continue; // whole lines only
                UltraOv::Ink ink(r.ink);
                UltraOv::text(r.t.c_str(), a.x, a.y + kLine / 2 + r.y - off, r.font);
            }
            if (first > 0 && !(tf && tf->err)) hint(true);
            if (more) hint(false);
            UltraOv::show();
            ultraPublish(snap, title, 0);
            draw = false;
        }
        const Keys k = keys();
        if (k.esc || k.ok || k.pick == 0) return;
        if (k.step) go(first + k.step);
        if (k.page) go(first + k.page * (count - 1));
        UltraRawEvent ev;
        while (ultraRawPop(ev)) {
            const int x = ev.x[0], y = ev.y[0];
            if (ev.n && !last) { sx = x; sy = y; from = first; drag = false; }
            else if (ev.n) {
                if (abs(y - sy) >= 14 || abs(x - sx) >= 24) drag = true;
                if (drag) go(from + (sy - y) / kLine);
            } else if (last && !drag && back.hit(sx, sy)) { ultraHapticTick(); return; }
            last = ev.n;
        }
        if (!draw) delay(8);
    }
}
String comma(float v, int digits) { String s(v, digits); s.replace('.', ','); return s; }
} // namespace UltraSheet

// Tile menu. hold = picture menu (2 x 2), else file menu (six places). Returns the index, -1 = back.
int ultraTiles(const String &title, const std::vector<const char *> &labels, int focus, bool hold) {
    using namespace UltraSheet;
    const int n = (int)labels.size();
    std::vector<Option> snap;
    for (const char *l : labels) snap.push_back({l, []() {}});
    snap.push_back({"Zurück", []() {}});
    if (focus < 0 || focus >= n) focus = 0;
    Screen scr;
    if (!scr.ok) { const int r = loopOptions(snap, MENU_TYPE_REGULAR, title.c_str(), focus); return r >= n ? -1 : r; }
    Raw raw;
    const Box back = backBox();
    auto at = [&](int x, int y) { for (int i = 0; i < n; ++i) if (tile(i, n, hold).hit(x, y)) return i; return back.hit(x, y) ? n : -1; };
    int last = 0, down = -1;
    bool draw = true;
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) draw = true;
        if (isSleeping || isScreenOff) { draw = true; delay(25); continue; }
        if (draw) {
            const auto &p = SparkUI::menu();
            frame(title);
            UltraOv::Ink ink(p.text);
            for (int i = 0; i < n; ++i) {
                const Box b = tile(i, n, hold);
                UltraOv::pill(b, i == focus ? p.active : p.surface, 255, 24);
                UltraOv::label(b, labels[i], UltraOv::s.W > UltraOv::s.H ? UltraOv::kFont : UltraOv::kFontTile);
            }
            UltraOv::show();
            ultraPublish(snap, title, focus);
            draw = false;
        }
        const Keys k = keys();
        if (k.esc) return -1;
        if (k.pick >= 0) return k.pick < n ? k.pick : -1;
        if (k.ok) return focus;
        if (k.step) { focus = (focus + k.step + n) % n; draw = true; }
        UltraRawEvent ev;
        while (ultraRawPop(ev)) {
            if (ev.n && !last) {
                down = ev.n == 1 ? at(ev.x[0], ev.y[0]) : -1;
                if (down >= 0 && down < n && down != focus) { focus = down; draw = true; }
            } else if (ev.n) {
                if (down >= 0 && at(ev.x[0], ev.y[0]) != down) down = -1; // slid off: no action
            } else if (last && down >= 0) {
                ultraHapticTick();
                return down < n ? down : -1;
            }
            last = ev.n;
        }
        if (!draw) delay(8);
    }
    return -1;
}

void ultraTextView(FS &fs, const String &path) {
    using namespace UltraSheet;
    Screen scr;
    if (!scr.ok) { displayError("Speicher knapp", true); return; }
    TextFile tf(fs, path);
    std::vector<Row> rows;
    Serial.printf("[Text] open %s %u B %s\n", path.c_str(), (unsigned)tf.size, tf.err ? "err" : "ok");
    read(path.substring(path.lastIndexOf('/') + 1), rows, &tf);
    Serial.printf("[Text] close lines=%u end=%d err=%d\n", (unsigned)tf.at.size(), tf.end, tf.err);
}

// pixels: "4032 x 3024", error text, or empty (no picture)
void ultraInfoView(FS &fs, const String &path, const String &pixels) {
    using namespace UltraSheet;
    File f = fs.open(path, FILE_READ);
    if (!f) { displayError("Datei fehlt", true); return; }
    const size_t size = f.size();
    const time_t when = f.getLastWrite();
    f.close();
    Screen scr;
    if (!scr.ok) { displayError("Speicher knapp", true); return; }
    const int slash = path.lastIndexOf('/');
    char date[24] = "-";
    struct tm t;
    if (when > 0 && localtime_r(&when, &t)) strftime(date, sizeof(date), "%d.%m.%Y %H:%M", &t);
    const auto &p = SparkUI::menu();
    std::vector<Row> rows;
    int y = 0;
    auto field = [&](const char *name, const String &value) {
        rows.push_back({name, UltraOv::kFontRead, p.secondary, y});
        const uint8_t *v = (const uint8_t *)value.c_str();
        size_t left = value.length();
        int vy = y + 26;
        std::string line;
        while (left) {
            const size_t used = UltraText::nextLine(UltraType::font(UltraOv::kFontValue), v, left, area().w, line);
            rows.push_back({line, UltraOv::kFontValue, p.text, vy});
            v += used; left -= used; vy += kLine;
        }
        y = max(y + 64, vy + 10); // one value line: 64, each further line + 28
    };
    field("Dateiname", path.substring(slash + 1));
    field("Grösse", size >= 1000000 ? comma(size / 1e6f, 1) + " MB" : size >= 1000 ? comma(size / 1e3f, 1) + " kB" : String((unsigned)size) + " B");
    if (pixels.length()) field("Auflösung", pixels);
    field("Speicher", &fs == &SD ? "SD-Karte" : "Uhr-Speicher");
    field("Ordner", slash > 0 ? path.substring(0, slash) : String("/"));
    field("Datum", date);
    Serial.printf("[View] info %s %u B %s\n", path.c_str(), (unsigned)size, pixels.c_str());
    read("Infos", rows, nullptr);
}
