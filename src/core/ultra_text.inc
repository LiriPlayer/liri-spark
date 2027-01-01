// E5 (25.12.2026, user «Go beides»): «Als Text» -> /SubGHz/Textdateien/<TT.MM_name>/<TT.MM_name>.txt + .html.
// Included by ultra_dplus.inc inside namespace UltraDp. D+ summary, list and foot button.
// Ausfall: .sub kaputt -> Meldung, nichts geschrieben; Browser-Bericht scheitert -> der Text ist schon da; Karte
// voll oder weg -> Meldung, die alten Dateien bleiben (geschrieben wird zuerst in eine zweite Datei).
static const char *const kTextDir = "/SubGHz/Textdateien";
static void *textGrow(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
// first bytes of the text file (all values are in its head)
static String textHead(const String &path) {
    String out;
    File f = SD.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); return out; }
    char *b = static_cast<char *>(malloc(1537));
    if (b) {
        const int k = f.read(reinterpret_cast<uint8_t *>(b), 1536);
        b[max(k, 0)] = 0;
        out = b;
        free(b);
    }
    f.close();
    return out;
}
static String textField(const String &head, const char *key) {   // "Frequenz     868,300 MHz" -> "868,300 MHz"
    int a = head.startsWith(key) ? 0 : head.indexOf(String("\n") + key);
    if (a < 0) return "";
    if (head[a] == '\n') ++a;
    int b = head.indexOf('\n', a);
    if (b < 0) b = head.length();
    String v = head.substring(a + strlen(key), b);
    v.trim();
    return v;
}
static String textBase(FS &fs, const String &path) {             // recording day, otherwise the date of the file
    String name = leaf(path);
    if (name.lastIndexOf('.') > 0) name = name.substring(0, name.lastIndexOf('.'));
    const String day = recDay(path);
    if ((path.startsWith("/SubGHz/Aufnahmen/") || path.startsWith("/SubGHz/Frequenzfinder/")) && day.length() >= 5 && day[day.length() - 3] == '.') return day.substring(day.length() - 5) + "_" + name;
    File f = fs.open(path, FILE_READ);
    const time_t when = f ? f.getLastWrite() : 0;
    if (f) f.close();
    struct tm t;
    char date[12] = "";
    if (when > 1704067200 && localtime_r(&when, &t)) strftime(date, sizeof date, "%d.%m_", &t);
    return date + name;
}
template<class Fill> static const char *textWrite(const String &dst, Fill fill) {
    const String fresh = dst + ".neu";
    if (SD.exists(fresh)) SD.remove(fresh);
    if (SD.exists(fresh + "tmp")) SD.remove(fresh + "tmp");
    if (const char *e = UltraMeter::LiveRec::writeFile(fresh, fill)) return e;      // reads back and checks
    if (SD.exists(dst)) SD.remove(dst);
    return SD.rename(fresh, dst) ? nullptr : "SD Schreibfehler";
}
// folder = result, full path. note = the text is there, but the page is not
static const char *textConvert(FS &fs, const String &path, String &folder, const char *&note) {
    note = nullptr;
    if (!setupSdCard()) return "SD fehlt";
    const uint32_t t0 = millis();
    File f = fs.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); return "Datei fehlt"; }
    const size_t size = f.size();
    UltraSub::Summary info;
    UltraSubTx::Loaded tx;
    UltraBits::Key key;
    const char *err = UltraSubTx::loadFile(f, info, tx, true);
    bool isKey = false;
    // Protocol file: the key table stays its text export, also now that it can be encoded and sent.
    if (info.hz && !info.raw && info.protocol[0] && size < 65536) {
        uint8_t *b = static_cast<uint8_t *>(malloc(size));
        if (b && f.seek(0) && f.read(b, size) == size && UltraBits::readKey(b, size, key)) { isKey = true; err = nullptr; }
        free(b);
    }
    f.close();
    if (err) return err;
    UltraBits::Report r;
    if (!isKey) if (const char *e = UltraBits::analyse(tx.plan.seg, tx.plan.n, r, textGrow, []() { UltraSubTx::breathe(); })) return e;
    const uint32_t t1 = millis();
    if (SD.totalBytes() <= SD.usedBytes() + uint64_t(tx.plan.n) * 30 + 65536) return "SD voll";
    if (!SD.exists("/SubGHz")) SD.mkdir("/SubGHz");
    if (!SD.exists(kTextDir) && !SD.mkdir(kTextDir)) return "SD Schreibfehler";
    // same source again: replaces its two files; another file of the same name gets its own folder
    const String base = textBase(fs, path), source = String(&fs == (FS *)&SD ? "" : "Uhr:") + path;
    String name;
    for (int i = 1; i < 100; ++i) {
        name = i == 1 ? base : base + "_" + String(i);
        folder = String(kTextDir) + "/" + name;
        if (!SD.exists(folder)) { if (!SD.mkdir(folder)) return "SD Schreibfehler"; break; }
        const String old = folder + "/" + name + ".txt";
        if (!SD.exists(old) || textField(textHead(old), "Quelle") == source) break;
        if (i == 99) return "Name belegt";
    }
    tm date{};
    char made[24] = "";
    if (UltraMeter::recClock(date)) strftime(made, sizeof made, "%d.%m.%Y %H:%M", &date);
    UltraBits::Meta m;
    m.name = name.c_str(); m.source = source.c_str(); m.made = made;
    m.hz = info.hz; m.dev = info.dev; m.fsk = info.dev != 0; m.preset = info.preset; m.protocol = info.protocol; m.spanUs = tx.plan.spanUs;
    const UltraBits::Key *k = isKey ? &key : nullptr;
    const String to = folder + "/" + name;
    err = textWrite(to + ".txt", [&](auto put) {
        return UltraBits::text(tx.plan.seg, tx.plan.n, m, r, k, textGrow, [&](const void *p, size_t n) { UltraSubTx::breathe(); return put(p, n); });
    });
    if (err) return err;
    note = textWrite(to + ".html", [&](auto put) {
        return UltraBits::html(tx.plan.seg, tx.plan.n, m, r, k, textGrow, [&](const void *p, size_t n) { UltraSubTx::breathe(); return put(p, n); });
    });
    Serial.printf("[Text] %s code=%d parts=%lu good=%lu kinds=%lu n=%u calcMs=%lu writeMs=%lu html=%s\n", folder.c_str(), int(r.m.code), (unsigned long)r.pkN,
                  (unsigned long)r.good, (unsigned long)r.grN, unsigned(tx.plan.n), (unsigned long)(t1 - t0), (unsigned long)(millis() - t1), note ? note : "ok");
    return nullptr;
}
// D+ summary. Times and the complete payload remain in the existing text viewer.
struct TextSummary {
    String name, freq, mod, code, kind, bits, hex;
    bool packet = false, more = false;
    String hub;
};
static Box textButton() { return wide() ? Box{46, 271, 410, 54} : Box{44, 348, 322, 54}; }
static void drawTextSummary(const TextSummary &v, int pressed) {
    const bool q = wide();
    const Box p = q ? Box{24, 72, 454, 266} : Box{24, 81, 362, 339};
    const int x = p.x + 20, w = p.w - 40;
    const auto &c = pal();
    head("SD \xC2\xB7 Textdateien", "Als Text");
    box(p, c.surface, 27);
    if (q) txt(v.name, 201, 40, F_FOOT, c.secondary, 233);
    else {
        icon(iFile, x + 10, 109, 23, c.secondary);
        txt(v.name, x + 32, 109, F_FOOT, kWhite, w - 32);
    }
    const int fy = q ? 99 : 139;
    txt(v.freq, x, fy, F_ROW, c.accent, 169);
    txt(v.mod, x + 174, fy, F_SUB, kWhite, w - 174);
    txt(v.code, x, fy + 25, F_SUB, 0xce59, v.hub.length() ? 169 : w);
    if (v.hub.length()) txt(v.hub, x + 174, fy + 25, F_SUB, 0xce59, w - 174);
    box({x, fy + 44, w, 1}, c.edge, 0);
    const int py = q ? 165 : 207;
    if (v.packet) {
        txt("Paket A", x, py, F_FOOT, kWhite);
        txt(v.kind, x + 92, py, F_SUB, 0xce59, w - 92);
        // Equal columns even in proportional Inter. 6/8 groups per row; up to 64 bits.
        const int cols = q ? 8 : 6, step = q ? (v.more ? 50 : 52) : 54;
        Ink ink(kWhite);
        for (int i = 0; i < (int)v.bits.length(); ++i) {
            const int group = i / 4, y = (q ? 193 : 237) + group / cols * 25;
            const char digit[] = {v.bits[i], 0};
            const int cx = x + group % cols * step + (i % 4) * 11 + 5;
            UltraOv::text(digit, cx - UltraOv::textW(digit, F_SMALL) / 2, y, F_SMALL);
        }
        if (v.more) txt("...", x + w - 14, q ? 218 : 287, F_SMALL, c.secondary);
        if (v.hex.length()) {
            txt("Hex", x, q ? 249 : 319, F_SMALL, c.secondary);
            txt(v.hex, x + 48, q ? 249 : 319, F_FOOT, c.secondary, w - 48);
        }
    } else {
        icon(iWave, x + 18, py + 44, 32, c.secondary);
        txt("Kein sicherer Takt", x + 52, py + 31, F_FOOT, kWhite);
        txt("Nur Zeiten, keine Bits", x + 52, py + 58, F_SUB, 0xce59);
    }
    const Box go = textButton();
    box(go, c.accent, 19);
    if (pressed == 1) outline(go, kWhite, 19);
    const int left = (sw() - UltraOv::textW("Text ansehen", F_TILE) - 34) / 2;
    icon(iFile, left + 11, go.y + 27, 24, kDark);
    txt("Text ansehen", left + 34, go.y + 27, F_TILE, kDark);
    footItem(footBox(0, 1), iBack, "Zur\xC3\xBC" "ck", pressed == 0);
}
static void textView(const String &folder) {
    const String name = leaf(folder), path = folder + "/" + name + ".txt";
    while (!returnToMenu && !ultraStopping()) {
        const String h = textHead(path);
        if (!h.length()) { displayError("Textdatei fehlt", true); return; }
        TextSummary v;
        v.name = name;
        v.freq = textField(h, "Frequenz");
        v.mod = textField(h, "Modulation");
        if (v.mod.indexOf(" (") > 0) v.mod = v.mod.substring(0, v.mod.indexOf(" ("));
        const int hub = v.mod.indexOf(", Hub ");
        if (hub > 0) { v.hub = v.mod.substring(hub + 2); v.mod = v.mod.substring(0, hub); }
        v.code = textField(h, "Kodierung");
        if (!v.code.length()) v.code = textField(h, "Protokoll");
        const int a = h.indexOf("\nPAKET A");
        if (a >= 0) {
            v.packet = true;
            const String p = h.substring(a);
            v.kind = textField(p, "PAKET A");
            v.hex = textField(p, "Hex");
            if (v.hex.indexOf("  (") > 0) v.hex = v.hex.substring(0, v.hex.indexOf("  ("));
            const int b = p.indexOf("\nBits  "), e = p.indexOf("\nHex");
            if (b >= 0) {
                String bits = p.substring(b + 7, e > b ? e : p.length());
                bits.replace("\n      ", "");
                bits.replace(" ", "");
                bits.trim();
                v.bits = bits.substring(0, 64);
                v.more = bits.length() > 64;
            }
        }
        const int action = choose("Als Text", [&](int pressed) { drawTextSummary(v, pressed); }, [&]() {
            return std::vector<Hit>{{footBox(0, 1), 0, "Zur\xC3\xBC" "ck"}, {textButton(), 1, "Text ansehen"}};
        });
        if (action != 1) return;
        rawOn(false);
        viewFile(SD, path);
    }
}
static void textExport(FS &fs, const String &path) {
    displayInfo("Wandelt um ...", false);
    String folder;
    const char *note = nullptr;
    if (const char *e = textConvert(fs, path, folder, note)) { displayError(e, true); return; }
    if (note) displayError(String("Browser-Bericht fehlt: ") + note, true);
    textView(folder);
}
// all converted signals, newest first
static void textList() {
    struct Item { String path; time_t when; String sub; };
    int focus = -1;
    while (!returnToMenu && !ultraStopping()) {
        std::vector<Item> items;
        File d = SD.open(kTextDir);
        if (d && d.isDirectory())
            for (File f = d.openNextFile(); f; f = d.openNextFile()) {
                const String n = leaf(f.name());
                if (f.isDirectory() && !n.startsWith(".")) items.push_back({String(kTextDir) + "/" + n, 0, ""});
                f.close();
            }
        if (d) d.close();
        for (auto &i : items) {
            File f = SD.open(i.path + "/" + leaf(i.path) + ".txt", FILE_READ);
            if (!f) continue;
            i.when = f.getLastWrite();
            f.close();
            const String h = textHead(i.path + "/" + leaf(i.path) + ".txt");
            const String code = textField(h, "Kodierung");
            i.sub = textField(h, "Frequenz") + " \xC2\xB7 " + (code.length() ? code : textField(h, "Protokoll"));
        }
        std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.when != b.when ? a.when > b.when : strcmp(a.path.c_str(), b.path.c_str()) > 0; });
        std::vector<Row> rows;
        for (auto &i : items) rows.push_back({iFile, leaf(i.path), i.sub.length() ? i.sub : String("Textdatei fehlt"), 0});
        const int a = listScreen("Ordner", "Textdateien", rows, focus);
        if (a < 0) return;
        focus = a;
        textView(items[a].path);
    }
}
