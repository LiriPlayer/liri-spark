// FB3-Backend-Implementierung (Claude 31.12.2026). Included by ultra_sub.inc nach ultra_finder.inc,
// damit UltraSubTx::play/loadFile, UltraMeter::withRadio/contact und UltraSub::inspect erreichbar sind.
#include <algorithm>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#ifndef ULTRA_SD_STAT   // PC test brings its own
#include <sys/stat.h>
#define ULTRA_SD_STAT(path, st) ::stat((String("/sd") + (path)).c_str(), st)
#endif
#include "ultra_remote.h"

namespace UltraRemote {
namespace {

constexpr char kBase[] = "/SubGHz/Fernbedienungen";
constexpr char kCatalog[] = "/SubGHz/Fernbedienungen/fertige.json";

std::vector<Remote> gMine;
bool gMineLoaded = false;
uint32_t gRev = 1;
std::vector<String> gCats;      // Rueckgabepuffer fuer catalogCats()
// ArduinoJson aus dem PSRAM bedienen (fertige.json ~350 KB, interner RAM knapp).
struct SpiramAllocator : ArduinoJson::Allocator {
    void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
    void deallocate(void *p) override { heap_caps_free(p); }
    void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};

bool rollingProto(const char *p) {
    if (!p) return false;
    static const char *const list[] = {"KeeLoq", "Keeloq", "Somfy", "Nice Flo", "NiceFlo", "Security",
                                       "FAAC", "BFT", "CAME_Atomo", "Hormann", "Star_Line", "Alutech",
                                       "Megacode", "Chamberlain"};
    for (auto s : list)
        if (strstr(p, s)) return true;
    return false;
}

// Liest eine .sub, prueft sie (UltraSub::inspect) und kopiert sie atomar nach dst.
// Setzt rolling aus dem Inhalt. false = Quelle fehlt/unlesbar/kein .sub.
bool copySubValidated(const String &src, const String &dst, bool &rolling) {
    rolling = false;
    File in = SD.open(src, FILE_READ);
    if (!in || in.isDirectory()) { if (in) in.close(); return false; }
    const size_t n = in.size();
    if (!n || n > 1024 * 1024) { in.close(); return false; }
    uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) { in.close(); return false; }
    struct Free { uint8_t *p; ~Free() { heap_caps_free(p); } } release{buf};
    const bool read = in.read(buf, n) == (int)n;
    in.close();
    if (!read) return false;
    UltraSub::Summary meta;
    if (UltraSub::inspect(buf, n, meta)) return false;    // kein verwertbares .sub
    const String tmp = dst + ".tmp";
    if (SD.exists(tmp)) return false;
    File out = SD.open(tmp, FILE_WRITE);
    if (!out) return false;
    bool ok = out.write(buf, n) == n;
    out.close();
    if (ok) { File v = SD.open(tmp, FILE_READ); ok = v && v.size() == n; if (v) v.close(); }
    if (!ok || SD.exists(dst) || !SD.rename(tmp, dst)) { SD.remove(tmp); return false; }
    rolling = rollingProto(meta.protocol);
    return true;
}

String newId() {
    for (int k = 0; k < 16; ++k) {
        char b[16];
        snprintf(b, sizeof(b), "R%08lX", (unsigned long)esp_random());
        if (!SD.exists(String(kBase) + "/" + b)) return String(b);
    }
    return String();
}

void ensureBase() {
    if (!SD.exists("/SubGHz")) SD.mkdir("/SubGHz");
    if (!SD.exists(kBase)) SD.mkdir(kBase);
}

Remote *findMine(const String &id) {
    for (auto &r : gMine)
        if (r.id == id) return &r;
    return nullptr;
}

SpiramAllocator alloc;
bool incomplete = false;
constexpr size_t maxMine = 64;

bool validId(const String &id) {
    if (id.length() != 9 || id[0] != 'R') return false;
    for (int i = 1; i <= 8; ++i)
        if (!isxdigit((unsigned char)id[i])) return false;
    return true;
}

String folder(const String &id) { return String(kBase) + "/" + id; }
String manifest(const String &id) { return folder(id) + "/fernbedienung.json"; }

bool readRemoteJson(const String &path, const String &id, Remote &r) {
    File f = SD.open(path, FILE_READ);
    if (!f || f.isDirectory()) return false;
    JsonDocument doc(&alloc);
    auto err = deserializeJson(doc, f);
    f.close();
    if (err || !doc["buttons"].is<JsonArray>() || doc["buttons"].size() > 48 ||
        !doc["name"].is<const char *>()) return false;
    r = Remote{};
    r.id = id;
    r.name = doc["name"].as<const char *>();
    if (!r.name.length()) r.name = id;
    r.glyph = doc["glyph"] | "Power";
    r.cat = doc["cat"] | "";
    r.btn.reserve(doc["buttons"].size());
    for (JsonObject bo : doc["buttons"].as<JsonArray>()) {
        if (!bo || !bo["sub"].is<const char *>()) return false;
        Btn b;
        b.name = bo["name"] | "";
        b.glyph = bo["glyph"] | "";
        b.sub = bo["sub"].as<const char *>();
        b.rolling = bo["rolling"] | false;
        int rep = bo["repeat"] | 1;
        b.repeat = rep < 1 ? 1 : rep > 20 ? 20 : rep;
        b.playable = b.sub.length() && SD.exists(b.sub);
        r.btn.push_back(std::move(b));
    }
    return true;
}

bool writeRemoteJson(const Remote &r, bool fresh) {
    JsonDocument doc(&alloc);
    doc["name"] = r.name;
    doc["glyph"] = r.glyph;
    doc["cat"] = r.cat;
    JsonArray arr = doc["buttons"].to<JsonArray>();
    for (const auto &b : r.btn) {
        JsonObject o = arr.add<JsonObject>();
        o["name"] = b.name;
        o["glyph"] = b.glyph;
        o["sub"] = b.sub;
        o["rolling"] = b.rolling;
        o["repeat"] = b.repeat;
    }
    if (doc.overflowed()) return false;
    const String path = manifest(r.id), tmp = path + ".tmp", bak = path + ".bak";
    if (tmp.length() != path.length()+4 || bak.length() != tmp.length()) return false;
    if (SD.exists(tmp) && !SD.remove(tmp)) return false;
    File out = SD.open(tmp, FILE_WRITE);
    if (!out) return false;
    const size_t expected = measureJson(doc);
    bool ok = serializeJson(doc, out) == expected;
    out.close();
    File v = SD.open(tmp, FILE_READ);
    ok = ok && v && v.size() == expected;
    v.close();
    if (ok && !fresh) {
        // A backup may be the only valid copy. Never overwrite it on a failed recovery.
        ok = (!SD.exists(bak) || SD.remove(bak)) && SD.rename(path, bak);
    }
    if (ok && SD.rename(tmp, path)) return true;
    if (ok && !fresh && !SD.rename(bak, path)) gMineLoaded = false;
    if (SD.exists(tmp)) SD.remove(tmp);
    return false;
}

bool referenced(const Remote &r, const String &path) {
    for (const auto &b : r.btn) if (b.sub == path) return true;
    return false;
}

// Only files owned by the remote, never an arbitrary path from JSON.
bool managed(const String &leaf) {
    if (!leaf.endsWith(".sub")) return false;
    if (leaf.length() == 13 && leaf[0] == 's')
        return validId(String("R") + leaf.substring(1,9));
    if (leaf[0] != 'b' || leaf.length() < 6 || leaf.length() > 7) return false;
    for (unsigned i=1; i<leaf.length()-4; ++i) if (!isdigit(leaf[i])) return false;
    return leaf.substring(1).toInt() < 48;
}

// Called after commit or on a marked, interrupted creation/deletion.
// Never recurse, and never clean a directory with unreadable metadata.
bool clean(const String &dir, const Remote *keep) {
    if (keep) {
        // A journal records only previous references and newly allocated names.
        // Ignore a torn last line. No copy starts before its entry is durable.
        File journal = SD.open(manifest(keep->id)+".txn", FILE_READ);
        if (!journal) return false;
        String leaf;
        const size_t bytes = journal.size();
        if (bytes > 96*14) return false;
        for (size_t i=0; i<bytes; ++i) {
            int c = journal.read();
            if (c<0) return false;
            if (c!='\n') { leaf += char(c); continue; }
            if (!managed(leaf)) return false;
            const String p = dir + "/" + leaf;
            if (!referenced(*keep,p) && SD.exists(p) && !SD.remove(p)) return false;
            if (leaf[0]=='s' && SD.exists(p+".tmp") && !SD.remove(p+".tmp")) return false;
            leaf = "";
        }
        journal.close();
        const String tmp = manifest(keep->id)+".tmp";
        return !SD.exists(tmp) || SD.remove(tmp);
    }
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) return false;
    bool ok = true;
    for (File e = d.openNextFile(); e; e = d.openNextFile()) {
        String name = e.name();
        String leaf = name.substring(name.lastIndexOf('/')+1);
        bool file = !e.isDirectory();
        e.close();
        if (!file) continue;
        const String p = dir + "/" + leaf;
        if (leaf == "fernbedienung.json.tmp" || leaf == "fernbedienung.json" ||
            leaf == "fernbedienung.json.bak" || managed(leaf) ||
            (leaf.endsWith(".tmp") && managed(leaf.substring(0,leaf.length()-4)))) {
            if (!SD.remove(p)) ok = false;
        }
    }
    d.close();
    if (!ok) return false;
    for (const char *suffix : {".txn",".new"}) {
        String marker = dir + "/fernbedienung.json" + suffix;
        if (SD.exists(marker) && !SD.remove(marker)) return false;
    }
    return SD.rmdir(dir);
}

void finish(const Remote &r) {
    const String path = manifest(r.id);
    if ((SD.exists(path+".bak") && !SD.remove(path+".bak")) ||
        !clean(folder(r.id),&r) || !SD.remove(path+".txn"))
        Serial.println("[Remote] SD cleanup pending");
}

// Size and time of each manifest as last read. An unchanged one is not read again: opening
// "Meine" with 64 remotes took 6 s (measured 1.1.2027). Changes from outside (USB drive, web,
// file manager) show up here, own changes only cost that one remote.
struct Stamp { String id; long size; long long time; };
std::vector<Stamp> gStamps;

void loadMine() {
    const uint32_t started = millis();
    unsigned fresh = 0;
    std::vector<Remote> old;
    std::vector<Stamp> stamps;
    if (gMineLoaded) old.swap(gMine);
    gMine.clear();
    stamps.swap(gStamps);
    incomplete = false;
    gMineLoaded = false;
    ++gRev;
    if (!setupSdCard()) { incomplete = true; return; }
    if (!SD.exists(kBase)) { gMineLoaded = true; return; }
    File d = SD.open(kBase);
    if (!d || !d.isDirectory()) { incomplete = true; return; }
    gMine.reserve(maxMine);
    bool directory = false;
    for (String name = d.getNextFileName(&directory); name.length(); name = d.getNextFileName(&directory)) {
        if (!directory) continue;
        const String id = name.substring(name.lastIndexOf('/')+1);
        if (id.endsWith(".del") && validId(id.substring(0,9)) && id.length()==13) {
            if (!clean(folder(id),nullptr)) incomplete = true;
            continue;
        }
        if (!validId(id)) continue;
        if (gMine.size() >= maxMine) { incomplete = true; continue; }
        const String path = manifest(id), bak = path + ".bak";
        struct stat st;
        const bool known = !ULTRA_SD_STAT(path, &st);
        if (known) {
            auto was = std::find_if(stamps.begin(), stamps.end(), [&](const Stamp &v) { return v.id == id; });
            auto have = std::find_if(old.begin(), old.end(), [&](const Remote &v) { return v.id == id; });
            if (was != stamps.end() && have != old.end() && was->size == long(st.st_size) &&
                was->time == (long long)(st.st_mtime)) {
                gStamps.push_back(*was);
                gMine.push_back(std::move(*have));
                continue;
            }
        }
        ++fresh;
        Remote r;
        if (!readRemoteJson(path,id,r)) {
            if (!readRemoteJson(bak,id,r)) {
                if (!SD.exists(path) && !SD.exists(bak) && SD.exists(path+".new")) {
                    if (!clean(folder(id),nullptr)) incomplete = true;
                } else incomplete = true;
                continue;
            }
            if (SD.exists(path) || !SD.rename(bak,path)) {
                incomplete = true;
                r.recovered = true; // readable, protect the only good backup
            }
        }
        if (!r.recovered && SD.exists(path+".new")) SD.remove(path+".new");
        if (!r.recovered && SD.exists(path+".txn")) finish(r);
        if (known && !r.recovered) gStamps.push_back({id, long(st.st_size), (long long)(st.st_mtime)});
        gMine.push_back(std::move(r));
    }
    gMineLoaded = true;
    Serial.printf("[Remote] mine=%u read=%u %lu ms\n", (unsigned)gMine.size(), fresh,
                  (unsigned long)(millis()-started));
}
// Sendet eine .sub-Datei sofort (kein 1,5-s-Halten). Nutzt denselben Lader + Player wie Datei-Senden.
struct RemoteStop {
    bool holding;
    uint32_t seq;
    bool cancelled() const {
        const auto &c = UltraMeter::contact;
        if (!holding) return false; // Normal taps use the player’s existing stop checks.
        return isScreenOff || isSleeping || ultraOverlayBusy() || returnToMenu || ultraStopping() || EscPress ||
               (holding && (!c.held(millis()) || c.seq != seq || abs(c.x-c.sx)>24 || abs(c.y-c.sy)>24));
    }
};

const char *playPath(const String &path, const RemoteStop &stop) {
    File f = SD.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); return "Datei fehlt"; }
    UltraSub::Summary meta;
    UltraSubTx::Loaded l;
    const char *err = UltraSubTx::loadFile(f, meta, l, false);
    f.close();
    if (err) return err;
    const char *res = "Funk belegt";
    if (stop.cancelled()) return "Abbruch";
    bool ok = UltraMeter::withRadio([&](Module &mod, SX1262 &radio) -> const char * {
        UltraSubTx::Stats st;
        if (stop.holding)
            res = UltraSubTx::play(mod, radio, l.plan, meta.hz, false, st, [&]() { return stop.cancelled(); });
        else res = UltraSubTx::play(mod, radio, l.plan, meta.hz, false, st);
        if (st.aborted && stop.cancelled()) { res = "Abbruch"; return nullptr; }
        return res;
    });
    return !ok && !res ? "Funkstopp prüfen" : res;
}

void addBtn(std::vector<Btn> &v, const String &n, const char *g) {
    Btn b;
    b.name = n;
    b.glyph = g;
    b.repeat = 1;
    v.push_back(std::move(b));
}

void buildTemplate(const String &t, std::vector<Btn> &v) {
    v.clear();
    if (t == "Schalter") {
        addBtn(v, "Ein", "On");
        addBtn(v, "Aus", "Off");
    } else if (t == "Mehrfachsteckdose") {
        const char *L[] = {"A", "B", "C", "D"};
        for (auto x : L) {
            addBtn(v, String(x) + " Ein", "On");
            addBtn(v, String(x) + " Aus", "Off");
        }
        addBtn(v, "Alle Ein", "On");
        addBtn(v, "Alle Aus", "Off");
    } else if (t == "Lüfter") {
        addBtn(v, "Ein/Aus", "Power");
        addBtn(v, "Stufe 1", "Fan1");
        addBtn(v, "Stufe 2", "Fan2");
        addBtn(v, "Stufe 3", "Fan3");
        addBtn(v, "Licht", "Light");
        addBtn(v, "Drehrichtung", "Mode");
        addBtn(v, "Timer", "Timer");
    } else if (t == "Licht") {
        addBtn(v, "Ein", "On");
        addBtn(v, "Aus", "Off");
        addBtn(v, "Heller", "Bright");
        addBtn(v, "Dunkler", "Dim");
        addBtn(v, "Wärmer", "Plus");
        addBtn(v, "Kälter", "Minus");
        addBtn(v, "Farbe", "Color");
        addBtn(v, "Modus", "Mode");
        addBtn(v, "Tempo", "Timer");
    } else if (t == "Heizung") {
        addBtn(v, "Ein", "On");
        addBtn(v, "Aus", "Off");
        addBtn(v, "Wärmer", "Plus");
        addBtn(v, "Kälter", "Minus");
        addBtn(v, "Stufe 1", "Fan1");
        addBtn(v, "Stufe 2", "Fan2");
        addBtn(v, "Stufe 3", "Fan3");
        addBtn(v, "Timer", "Timer");
    } else if (t == "Storen") {
        addBtn(v, "Hoch", "Up");
        addBtn(v, "Stopp", "Stop");
        addBtn(v, "Runter", "Down");
    } else if (t == "Steuerkreuz") {
        addBtn(v, "Ein/Aus", "Power");
        addBtn(v, "Hoch", "Up");
        addBtn(v, "Runter", "Down");
        addBtn(v, "Links", "Left");
        addBtn(v, "Rechts", "Right");
        addBtn(v, "OK", "Ok");
        addBtn(v, "Zurück", "Back");
        addBtn(v, "Menü", "Menu");
    }
    // "Frei" und Unbekanntes: leer
}

} // namespace

uint32_t revision() { return gRev; }

const std::vector<Remote> &mine() {
    if (!gMineLoaded) loadMine();
    return gMine;
}

// fertige.json bleibt als Rohtext im PSRAM, gemerkt wird nur, wo jedes Modell steht.
// Eingelesen wird je Modell: ArduinoJson vergleicht jeden Text mit allen bisherigen desselben
// Dokuments, am Stueck dauerte das 15 s (gemessen 1.1.2027).
struct Span { uint32_t at, len; };
struct CatalogCat { String label; std::vector<Span> models; };
static char *catalogText = nullptr;
static std::vector<CatalogCat> catalogIndex;

// Springt im Rohtext von Wert zu Wert, ohne ihn zu deuten. Jeder Fehler setzt ok=false.
struct JsonWalk {
    const char *p, *end;
    bool ok = true;
    char peek() {
        while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
        return p < end ? *p : 0;
    }
    bool take(char c) {
        if (ok && peek() == c) { ++p; return true; }
        return ok = false;
    }
    void text() {
        if (!take('"')) return;
        while (p < end && *p != '"') p += *p == '\\' ? 2 : 1;
        if (p >= end) { ok = false; return; }
        ++p;
    }
    void skip() {
        int depth = 0;
        do {
            const char c = peek();
            if (c == '"') text();
            else if (c == '{' || c == '[') { ++depth; ++p; }
            else if (c == '}' || c == ']') { if (--depth < 0) ok = false; ++p; }
            else if (depth && (c == ',' || c == ':')) ++p;
            else {
                const char *from = p;
                while (p < end && (isalnum((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.')) ++p;
                if (p == from) ok = false;
            }
        } while (ok && depth);
    }
    // each() muss genau einen Wert verbrauchen.
    template <class F> void array(F each) {
        if (!take('[')) return;
        if (peek() == ']') { ++p; return; }
        do { each(); } while (ok && peek() == ',' && take(','));
        take(']');
    }
    template <class F> void object(F each) {
        if (!take('{')) return;
        if (peek() == '}') { ++p; return; }
        do {
            peek();
            const char *from = p + 1;
            text();
            const size_t n = ok ? p - from - 1 : 0;
            if (!take(':')) return;
            peek();
            each(from, n);
        } while (ok && peek() == ',' && take(','));
        take('}');
    }
};
static bool isKey(const char *k, size_t n, const char *want) {
    return n == strlen(want) && !memcmp(k, want, n);
}

void releaseCatalog() {
    heap_caps_free(catalogText);
    catalogText = nullptr;
    std::vector<CatalogCat>().swap(catalogIndex);
    gCats.clear();
}

static bool indexCatalog(size_t n) {
    JsonWalk w{catalogText, catalogText + n};
    bool found = false;
    w.object([&](const char *k, size_t len) {
        if (!isKey(k, len, "cats")) { w.skip(); return; }
        found = true;
        w.array([&] {
            CatalogCat c;
            bool models = false;
            w.object([&](const char *key, size_t m) {
                const char *from = w.p;
                if (isKey(key, m, "models")) {
                    models = true;
                    w.array([&] {
                        if (w.peek() != '{') { w.ok = false; return; }
                        const char *start = w.p;
                        w.skip();
                        c.models.push_back({uint32_t(start - catalogText), uint32_t(w.p - start)});
                    });
                    return;
                }
                w.skip();
                if (w.ok && isKey(key, m, "label")) {
                    JsonDocument doc(&alloc);
                    if (deserializeJson(doc, from, size_t(w.p - from))) w.ok = false;
                    else c.label = doc | "";
                }
            });
            if (!models || !c.label.length()) w.ok = false;
            if (w.ok) catalogIndex.push_back(std::move(c));
        });
    });
    return w.ok && found && !w.peek();
}

const std::vector<String> &catalogCats() {
    releaseCatalog();
    if (!setupSdCard()) return gCats;
    File f = SD.open(kCatalog,FILE_READ);
    if (!f || f.isDirectory()) return gCats;
    const uint32_t started = millis();
    const size_t n = f.size();
    catalogText = n ? static_cast<char *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) : nullptr;
    const bool read = catalogText && f.read(reinterpret_cast<uint8_t *>(catalogText),n) == n;
    f.close();
    if (!read) { releaseCatalog(); return gCats; }
    const uint32_t loaded = millis();
    const bool ok = indexCatalog(n);
    Serial.printf("[Remote] catalog read=%lu index=%lu ms\n",(unsigned long)(loaded-started),
                  (unsigned long)(millis()-loaded));
    if (!ok) {
        Serial.println("[Remote] catalog: defekt");
        releaseCatalog();
        return gCats;
    }
    for (auto &c : catalogIndex) gCats.push_back(c.label);
    return gCats;
}

size_t modelCount(const String &cat) {
    for (auto &c : catalogIndex)
        if (cat == c.label) return c.models.size();
    return 0;
}

bool loadWarning() { return incomplete; }
void reload() { loadMine(); }

// Ein defektes Modell verwirft die ganze Kategorie, die uebrigen bleiben nutzbar.
std::vector<Remote> catalogList(const String &cat) {
    std::vector<Remote> out;
    if (!setupSdCard()) return out;
    if (gCats.empty()) catalogCats();
    const uint32_t started = millis();
    for (auto &c : catalogIndex) {
        if (cat != c.label) continue;
        out.reserve(c.models.size());
        for (auto &span : c.models) {
            JsonDocument m(&alloc);
            auto err = deserializeJson(m, static_cast<const char *>(catalogText + span.at), size_t(span.len));
            bool valid = !err && m["name"].is<const char *>() && m["id"].is<const char *>() &&
                         m["buttons"].is<JsonArray>() && m["buttons"].size() <= 48;
            if (valid)
                for (JsonObject bo : m["buttons"].as<JsonArray>())
                    valid = valid && bo["sub"].is<const char *>() && bo["playable"].is<bool>();
            if (!valid) {
                Serial.printf("[Remote] catalog: Modell %u defekt\n", (unsigned)out.size());
                return {};
            }
            Remote r;
            r.builtin = true;
            r.cat = cat;
            r.id = String("cat:") + (const char *)(m["id"] | "");
            r.name = (const char *)(m["name"] | "");
            r.glyph = (const char *)(m["glyph"] | "Power");
            r.btn.reserve(m["buttons"].size());
            for (JsonObject bo : m["buttons"].as<JsonArray>()) {
                Btn b;
                b.name = (const char *)(bo["name"] | "");
                b.glyph = (const char *)(bo["glyph"] | "");
                b.sub = (const char *)(bo["sub"] | "");
                b.playable = bo["playable"] | false;
                b.rolling = bo["rolling"] | false;
                b.repeat = 1;
                r.btn.push_back(std::move(b));
            }
            out.push_back(std::move(r));
        }
        break;
    }
    Serial.printf("[Remote] list=%lu ms\n", (unsigned long)(millis()-started));
    return out;
}

const char *send(const Remote &r, int i) {
    if (i < 0 || i >= (int)r.btn.size()) return "Taste leer";
    const Btn &b = r.btn[i];
    if (!b.sub.length()) return "Keine Aufnahme";
    if (!b.playable) return "Nur Ansicht";
    return playPath(b.sub,RemoteStop{false,0});
}

void hold(const Remote &r, int i, bool down) {
    if (!down || i<0 || i>=int(r.btn.size())) return;
    const Btn &b = r.btn[i];
    if (!b.sub.length() || !b.playable) return;
    const RemoteStop stop{true, UltraMeter::contact.seq};
    while (!stop.cancelled()) {
        if (playPath(b.sub,stop)) break;
        for (int k=0; k<6 && !stop.cancelled(); ++k) delay(10);
    }
}

// The live Remote stays untouched until the new manifest is in place.
bool commit(Remote &next, const Remote *before) {
    if (!validId(next.id) || next.builtin || next.recovered || next.btn.size()>48 || !setupSdCard()) return false;
    const String dir = folder(next.id), path = manifest(next.id);
    const bool fresh = !before;
    if (fresh) {
        if (SD.exists(dir) || !SD.mkdir(dir)) return false;
    } else if (!SD.exists(path)) return false;
    // Read this one again next time, whatever happens below (also finishes a pending cleanup).
    gStamps.erase(std::remove_if(gStamps.begin(), gStamps.end(), [&](const Stamp &v) { return v.id == next.id; }),
                  gStamps.end());
    const String marker = path + (fresh ? ".new" : ".txn");
    if (!fresh && SD.exists(marker)) {
        finish(*before);
        if (SD.exists(marker)) return false;
    }
    File start = SD.open(marker, FILE_WRITE);
    if (!start) { if (fresh) SD.rmdir(dir); return false; }
    size_t bytes = 0;
    auto record = [&](const String &leaf) {
        const String line = leaf + "\n";
        bytes += leaf.length()+1;
        return start.write((const uint8_t *)line.c_str(),line.length()) == leaf.length()+1;
    };
    bool ok = true;
    const String prefix = dir + "/";
    if (before) for (auto &old : before->btn) {
        if (!old.sub.startsWith(prefix) || referenced(next,old.sub)) continue;
        const String leaf = old.sub.substring(prefix.length());
        if (managed(leaf) && !record(leaf)) { ok=false; break; }
    }
    for (auto &b : next.btn) {
        if (!ok) break;
        if (!b.sub.length()) { b.playable = b.rolling = false; continue; }
        if (before && b.sub.startsWith(prefix) && managed(b.sub.substring(prefix.length())) &&
            referenced(*before,b.sub)) {
            b.playable = SD.exists(b.sub);
            continue;
        }
        char leaf[16];
        snprintf(leaf,sizeof leaf,"/s%08lX.sub",(unsigned long)esp_random());
        const String dst = dir + leaf;
        bool rolling = false;
        if (dst.length()!=dir.length()+14 || SD.exists(dst) || SD.exists(dst+".tmp") || referenced(next,dst))
            { ok=false; break; }
        if (!fresh) {
            if (!record(leaf+1)) { ok=false; break; }
            start.flush();
            if (start.size()!=bytes) { ok=false; break; }
        }
        if (!copySubValidated(b.sub,dst,rolling)) { ok=false; break; }
        b.sub = dst;
        b.playable = !fresh || b.playable;
        b.rolling = b.rolling || rolling;
    }
    start.close();
    if (!ok || !writeRemoteJson(next,fresh)) {
        if (fresh) clean(dir,nullptr);
        else if (clean(dir,before)) SD.remove(marker);
        return false;
    }
    if (fresh) SD.remove(marker);
    else finish(next);
    ++gRev;
    return true;
}

static Remote *insertRemote(Remote &r) {
    if (!gMineLoaded) loadMine();
    if (!gMineLoaded || gMine.size() >= maxMine || !setupSdCard()) return nullptr;
    ensureBase();
    r.id = newId();
    r.builtin = false;
    if (!r.name.length()) r.name = "Fernbedienung";
    if (!commit(r,nullptr)) return nullptr;
    gMine.push_back(std::move(r));
    return &gMine.back();
}

Remote *create(const String &name, const String &tmpl) {
    Remote r;
    r.name = name;
    r.glyph = "Power";
    buildTemplate(tmpl,r.btn);
    return insertRemote(r);
}

Remote *copyFromCatalog(const Remote &builtin) {
    if (!builtin.builtin || builtin.btn.size()>48) return nullptr;
    Remote r = builtin;
    return insertRemote(r);
}

bool save(Remote &r) {
    Remote *stored = findMine(r.id);
    if (!stored || !gMineLoaded || stored->recovered) return false;
    Remote next = r;
    if (!commit(next,stored)) return false;
    *stored = std::move(next);
    if (&r != stored) r = *stored;
    return true;
}

bool rename(Remote &r, const String &name) {
    if (!name.length()) return false;
    Remote next = r;
    next.name = name;
    if (!save(next)) return false;
    r = std::move(next);
    return true;
}

bool remove(const String &id) {
    if (!validId(id) || !setupSdCard()) return false;
    if (!gMineLoaded) loadMine();
    Remote *stored = findMine(id);
    if (!stored) return false;
    const String dir = folder(id), deleted = dir + ".del";
    if (SD.exists(deleted) || !SD.rename(dir,deleted)) return false;
    gMine.erase(gMine.begin() + (stored-gMine.data()));
    ++gRev;
    return clean(deleted,nullptr);
}

// ---- Anlernen (FB6) ----
namespace {
using UltraMeter::Finder::Learner;
constexpr char kLearned[] = "/SubGHz/Fernbedienungen/anlernen.sub";
constexpr uint32_t kSameOriginal = 120000;              // ms: die naechste Taste gehoert zum selben Original
struct Marked { String sub; uint32_t mark; };
struct Teach {
    Remote *r = nullptr;                                // Arbeitskopie der UI, gilt bis learnCancel/Keep
    int i = 0;
    Learn state;
    char text[64] = {};
    Learner *ear = nullptr;
    bool follow = true;                                 // false nach "Nochmals": ueberall suchen
    int khz = 0;
    uint32_t mark = 0;
    String lockId; int lockKHz = 0; uint32_t lockAt = 0;
    std::vector<Marked> marks;                          // schon berechnete Kennungen
    void say(const char *s) { strlcpy(text, s, sizeof text); state.step = text; }
    void fresh() { state = Learn{}; khz = 0; mark = 0; say("Suche"); }
    uint32_t markFor(const String &sub) {
        for (auto &m : marks) if (m.sub == sub) return m.mark;
        const uint32_t m = UltraMeter::Finder::fileMark(sub);
        if (marks.size() >= 48) marks.erase(marks.begin());
        marks.push_back({sub, m});
        return m;
    }
} teach;
} // namespace

bool learnStart(Remote &r, int i) {
    learnCancel();
    if (r.builtin || r.recovered || i < 0 || i >= int(r.btn.size()) || !setupSdCard() || !findMine(r.id)) return false;
    teach.r = &r;
    teach.i = i;
    teach.follow = true;
    teach.fresh();
    return true;
}

Learn learnPoll() { return teach.state; }

bool learnTick() {
    if (!teach.ear) return false;
    const auto e = teach.ear->tick();
    if (e == Learner::None) return false;
    teach.state.rssi = 0;
    if (e == Learner::Weak || e == Learner::Unclear) teach.state.rssi = teach.ear->s.hitDbm;
    if (e == Learner::Weak) teach.say("Zu schwach, näher");
    if (e == Learner::Unclear) teach.say("Unklar, nochmals");
    if (e == Learner::Everywhere) teach.say("Suche überall");
    if (e == Learner::Pause) { teach.say("Pause"); teach.state.paused = true; }
    return true;
}

int learnListen(const std::function<int()> &view) {
    if (!teach.r || teach.ear) return learnFailed;
    struct Ear {
        Ear() { teach.ear = new (std::nothrow) Learner; }
        ~Ear() { delete teach.ear; teach.ear = nullptr; }
    } ear;
    if (!teach.ear || !teach.ear->prepare()) { Serial.println("[Learn] RAM fehlt"); return learnFailed; }
    const bool same = teach.follow && teach.lockKHz && teach.lockId == teach.r->id && millis()-teach.lockAt < kSameOriginal;
    const int a = teach.ear->listen(same ? teach.lockKHz : 0, view);
    if (teach.ear->event != Learner::Good) return a;
    String name;
    uint32_t mark = 0;
    teach.state.rssi = teach.ear->s.hitDbm;
    if (const char *e = teach.ear->store(kLearned, name, mark)) { teach.say(e); teach.state.rssi = 0; return a; }
    teach.khz = teach.ear->khz;
    teach.mark = mark;
    teach.state.done = true;
    teach.state.rolling = rollingProto(name.c_str());
    for (int k = 0; mark && !teach.state.dup && k < int(teach.r->btn.size()); ++k) {
        const String &sub = teach.r->btn[k].sub;
        if (k != teach.i && sub.length()) teach.state.dup = teach.markFor(sub) == mark;
    }
    char text[64];
    snprintf(text, sizeof text, "%d,%02d MHz%s%s", teach.khz/1000, teach.khz%1000/10, name.length() ? "  " : "", name.c_str());
    teach.say(text);
    return a;
}

const char *learnTest() {
    if (!teach.r || !teach.state.done) return "Keine Aufnahme";
    return playPath(kLearned, RemoteStop{false, 0});
}

bool learnKeep() {
    if (!teach.r || !teach.state.done) return false;
    Remote next = *teach.r;
    Btn &b = next.btn[teach.i];
    b.sub = kLearned;
    b.playable = true;
    b.rolling = teach.state.rolling;
    b.repeat = 1;
    if (!save(next)) return false;                      // die alte Aufnahme bleibt
    *teach.r = next;
    teach.marks.push_back({next.btn[teach.i].sub, teach.mark});
    teach.lockId = next.id;
    teach.lockKHz = teach.khz;
    teach.lockAt = millis();
    learnCancel();
    return true;
}

bool learnRetry() {
    if (!teach.r) return false;
    teach.follow = false;
    teach.fresh();
    return true;
}

void learnCancel() {
    if (teach.r && teach.state.done && setupSdCard() && SD.exists(kLearned)) SD.remove(kLearned);
    teach.r = nullptr;
    teach.state = Learn{};
}

const std::vector<String> &templates() {
    static const std::vector<String> t = {"Schalter", "Mehrfachsteckdose", "Lüfter", "Licht",
                                           "Heizung", "Storen", "Steuerkreuz", "Frei"};
    return t;
}

// Serial-Tests: "nav remote:<what>". "home" faellt an die UI zurueck (false).
bool usb(const String &what) {
    struct FreeCatalog { ~FreeCatalog() { releaseCatalog(); } } freeCatalog;
    if (what == "list") {
        if (!gMineLoaded) loadMine();
        if (incomplete) Serial.println("[Remote] Liste unvollstaendig: SD/Daten oder >64");
        Serial.printf("[Remote] mine=%u\n", (unsigned)gMine.size());
        for (auto &r : gMine)
            Serial.printf("  %s  \"%s\"  %u Tasten\n", r.id.c_str(), r.name.c_str(), (unsigned)r.btn.size());
        const auto &cats = catalogCats();
        Serial.printf("[Remote] katalog cats=%u\n", (unsigned)cats.size());
        for (auto &c : cats) Serial.printf("  %s\n", c.c_str());
        return true;
    }
    if (what == "cats") {
        for (auto &c : catalogCats()) Serial.printf("  %s\n", c.c_str());
        return true;
    }
    if (what.startsWith("cat:")) {
        auto l = catalogList(what.substring(4));
        Serial.printf("[Remote] cat \"%s\" -> %u Modelle\n", what.substring(4).c_str(), (unsigned)l.size());
        for (auto &m : l) Serial.printf("  %s  \"%s\"  %u Tasten\n", m.id.c_str(), m.name.c_str(), (unsigned)m.btn.size());
        return true;
    }
    if (what.startsWith("open:")) {
        if (!gMineLoaded) loadMine();
        Remote *r = findMine(what.substring(5));
        if (!r) { Serial.println("[Remote] id unbekannt"); return true; }
        for (size_t i = 0; i < r->btn.size(); ++i)
            Serial.printf("  [%u] \"%s\" %s %s%s\n", (unsigned)i, r->btn[i].name.c_str(),
                          r->btn[i].glyph.c_str(), r->btn[i].sub.c_str(),
                          r->btn[i].playable ? "" : " (nur Ansicht)");
        return true;
    }
    if (what.startsWith("mk:")) {                       // mk:<tmpl>:<name>
        const int c = what.indexOf(':', 3);
        const String tmpl = c < 0 ? what.substring(3) : what.substring(3, c);
        const String name = c < 0 ? String() : what.substring(c + 1);
        Remote *r = create(name, tmpl);
        Serial.printf("[Remote] create %s -> %s\n", tmpl.c_str(), r ? r->id.c_str() : "FEHLER");
        return true;
    }
    if (what.startsWith("raws:")) {                     // raws:<kHz>,<datei.raws> im offenen Anlern-Bildschirm
        const int c = what.indexOf(',');
        if (c < 0) return true;
        UltraMeter::Finder::learnRawsKHz = what.substring(5, c).toInt();
        UltraMeter::Finder::learnRaws = what.substring(c + 1);
        Serial.println("[Learn] raws");
        return true;
    }
    if (what.startsWith("rm:")) {
        const bool ok = remove(what.substring(3));
        if (!ok) { Serial.println("[Remote] remove FEHLER"); return true; }
        Serial.printf("[Remote] remove %s (mine=%u)\n", what.substring(3).c_str(), (unsigned)gMine.size());
        return true;
    }
    if (what.startsWith("send:")) {                     // send:<id>:<i>  (nur eigene)
        const int c = what.lastIndexOf(':');
        const String id = what.substring(5, c);
        const String number = what.substring(c+1);
        if (c<=5 || !number.length() || number.length()>2 || !isdigit(number[0]) ||
            (number.length()==2 && !isdigit(number[1]))) {
            Serial.println("[Remote] Taste ungueltig"); return true;
        }
        const int idx = number.toInt();
        if (!gMineLoaded) loadMine();
        Remote *r = findMine(id);
        if (!r) { Serial.println("[Remote] id unbekannt"); return true; }
        const char *e = send(*r, idx);
        Serial.printf("[Remote] send %s[%d] -> %s\n", id.c_str(), idx, e ? e : "ok");
        return true;
    }
    return false;                                       // "home" u. a. an die UI
}

} // namespace UltraRemote
