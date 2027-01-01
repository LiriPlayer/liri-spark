// E8 (28.12.2026) · references to files for Dateien › Zuletzt. Included by sd_functions.cpp.
// Pinned: NVS "ultra-ui/pins", one line per file ("S/path" card, "I/path" watch), no fixed number.
// Recent: the last five opened files, RAM only. A file that is missing is hidden, never forgotten: the card may
// be out. The next pin or unpin drops pins of missing files (card mounted). Ausfall: NVS full -> message, the old list stays.
struct UltraRef { String path; bool sd, pin; };
static std::vector<String> ultraRecents;
bool ultraStopping();
void ultraLevelFile(const String &path); // ultra_sub.inc
static String ultraRefKey(FS &fs, const String &path) { return String(&fs == (FS *)&SD ? "S" : "I") + path; }
static std::vector<String> ultraPins() {
    std::vector<String> v;
    Preferences p;
    String s;
    if (p.begin("ultra-ui", true)) { if (p.isKey("pins")) s = p.getString("pins", ""); p.end(); }
    for (int a = 0; a < (int)s.length();) {
        int b = s.indexOf('\n', a);
        if (b < 0) b = s.length();
        if (b > a) v.push_back(s.substring(a, b));
        a = b + 1;
    }
    return v;
}
static bool ultraPinsWrite(const std::vector<String> &v) {
    String s;
    for (auto &x : v) s += x + "\n";
    Preferences p;
    bool ok = p.begin("ultra-ui", false);
    if (ok) ok = v.empty() ? !p.isKey("pins") || p.remove("pins") : p.putString("pins", s) == s.length();
    p.end();
    if (!ok) displayError("Speicherfehler", true);
    return ok;
}
static bool ultraIsPinned(FS &fs, const String &path) {
    const auto v = ultraPins();
    return std::find(v.begin(), v.end(), ultraRefKey(fs, path)) != v.end();
}
static bool ultraPin(FS &fs, const String &path, bool on) {
    auto v = ultraPins();
    const String k = ultraRefKey(fs, path);
    v.erase(std::remove_if(v.begin(), v.end(), [&](const String &x) {
        const String p = x.substring(1);
        return x == k || (x[0] == 'S' ? sdcardMounted && !SD.exists(p) : !LittleFS.exists(p));
    }), v.end());
    if (on) v.push_back(k);
    return ultraPinsWrite(v);
}
void ultraRecentAdd(FS &fs, const String &path) {
    const String k = ultraRefKey(fs, path);
    ultraRecents.erase(std::remove(ultraRecents.begin(), ultraRecents.end(), k), ultraRecents.end());
    ultraRecents.insert(ultraRecents.begin(), k);
    if (ultraRecents.size() > 5) ultraRecents.pop_back();
}
// renamed or moved: the references follow
static void ultraRefMoved(FS &from, const String &path, FS &to, const String &now) {
    const String a = ultraRefKey(from, path), b = ultraRefKey(to, now);
    for (auto &x : ultraRecents) if (x == a) x = b;
    auto v = ultraPins();
    bool hit = false;
    for (auto &x : v) if (x == a) { x = b; hit = true; }
    if (hit) ultraPinsWrite(v);
}
static std::vector<UltraRef> ultraRefs() {
    std::vector<UltraRef> out;
    const auto pins = ultraPins();
    auto add = [&](const String &k, bool pin) {
        const bool sd = k[0] == 'S';
        const String p = k.substring(1);
        if (sd ? sdcardMounted && SD.exists(p) : LittleFS.exists(p)) out.push_back({p, sd, pin});
    };
    for (auto &k : pins) add(k, true);
    for (auto &k : ultraRecents) if (std::find(pins.begin(), pins.end(), k) == pins.end()) add(k, false);
    return out;
}
