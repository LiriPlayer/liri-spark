// Liri Spark P3: load the standard pictures into /LiriSpark/start and
// /LiriSpark/zifferblatt from the GitHub release "standardbilder" (HTTPS with
// the built-in Mozilla CA bundle) or, for offline tests, from an SD folder.
// Never touches files that are not ours (see ultra_std.h). Every file is
// written as <name>.part, checked (size + SHA-256) and only then renamed.
#if __has_include(<ultra_ui.h>)
extern "C" {
#include <esp_mem.h>
}
#include "ultra_std.h"
#include "core/display.h"
#include "core/sd_functions.h"
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <SD.h>
#include <WiFi.h>
#include <globals.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <new>

extern const uint8_t liriCaStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t liriCaEnd[] asm("_binary_x509_crt_bundle_end");

namespace {
const char *const kBase = "https://github.com/LiriPlayer/liri-spark/releases/download/standardbilder/";
const char *const kList = "liste.txt";
const char *const kRecord = "/LiriSpark/standard.txt";
constexpr size_t kMaxList = 8192; // E4: 32 entries

// The SDK normally puts both 16 KiB TLS record buffers in internal SRAM.
// Keep that memory for Wi-Fi and certificate verification. Only the active
// picture worker uses PSRAM for large TLS allocations. The SDK free function
// handles either heap. All other tasks keep the SDK allocator.
std::atomic<TaskHandle_t> tlsOwner{nullptr};
void *pictureTlsAlloc(size_t count, size_t size) {
    if (count && size <= SIZE_MAX / count && count * size >= 4096 &&
        tlsOwner.load() == xTaskGetCurrentTaskHandle()) {
        return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return MBEDTLS_PLATFORM_STD_CALLOC(count, size);
}

struct Rec {
    char path[56];
    char sha[65];
};
constexpr int kMaxRec = UltraStd::kMaxEntries * 2;
Rec *rec = nullptr; // PSRAM, only while a run is active
int recN = 0;
constexpr size_t kBuf = 2048;
// Buffers live on the heap: the serial command task has a small stack.
struct Buf {
    uint8_t *p = (uint8_t *)heap_caps_malloc(kBuf, MALLOC_CAP_8BIT);
    ~Buf() { heap_caps_free(p); }
};

void hex(const uint8_t *d, char *out) {
    static const char *h = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[2 * i] = h[d[i] >> 4]; out[2 * i + 1] = h[d[i] & 15]; }
    out[64] = 0;
}
// SHA-256 of an SD file, "" if missing. Streams in 2 KB blocks.
bool shaFile(const String &path, char *out, uint32_t *size = nullptr) {
    out[0] = 0;
    File f = SD.open(path, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); return false; }
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    Buf b;
    if (!b.p) { f.close(); mbedtls_sha256_free(&c); return false; }
    uint32_t total = 0;
    int n;
    while ((n = f.read(b.p, kBuf)) > 0) { mbedtls_sha256_update(&c, b.p, n); total += n; }
    f.close();
    uint8_t d[32];
    mbedtls_sha256_finish(&c, d);
    mbedtls_sha256_free(&c);
    hex(d, out);
    if (size) *size = total;
    return true;
}
void recLoad() {
    recN = 0;
    File f = SD.open(kRecord, FILE_READ);
    if (!f) return;
    while (f.available() && recN < kMaxRec) {
        String l = f.readStringUntil('\n');
        l.trim();
        if (l.length() < 67 || l[64] != ' ' || l.length() - 65 >= sizeof(rec[0].path)) continue;
        if (!UltraStd::hex64(l.c_str(), 64)) continue;
        memcpy(rec[recN].sha, l.c_str(), 64);
        rec[recN].sha[64] = 0;
        strlcpy(rec[recN].path, l.c_str() + 65, sizeof(rec[0].path));
        ++recN;
    }
    f.close();
}
const char *recGet(const String &path) {
    for (int i = 0; i < recN; ++i)
        if (!UltraStd::strcasecmp_(rec[i].path, path.c_str())) return rec[i].sha;
    return "";
}
void recSet(const String &path, const char *sha) {
    for (int i = 0; i < recN; ++i)
        if (!UltraStd::strcasecmp_(rec[i].path, path.c_str())) { strlcpy(rec[i].sha, sha, 65); return; }
    if (recN >= kMaxRec || path.length() >= sizeof(rec[0].path)) return;
    strlcpy(rec[recN].path, path.c_str(), sizeof(rec[0].path));
    strlcpy(rec[recN].sha, sha, 65);
    ++recN;
}
bool recSave() {
    const String tmp = String(kRecord) + ".part";
    SD.remove(tmp);
    File f = SD.open(tmp, FILE_WRITE);
    if (!f) return false;
    f.print("# Liri Spark Standardbilder: nur diese Dateien darf die Uhr ersetzen (wenn unverändert)\n");
    for (int i = 0; i < recN; ++i) f.printf("%s %s\n", rec[i].sha, rec[i].path);
    f.close();
    SD.remove(kRecord);
    return SD.rename(tmp, kRecord);
}

// Source: HTTPS release or SD folder (offline test).
struct Source {
    String dir; // "" = network
    // Copies the named file into dst (open for writing), at most limit bytes.
    // Returns bytes written or -1.
    long get(const char *name, File &dst, size_t limit) {
        if (dir.length()) {
            File f = SD.open(dir + "/" + name, FILE_READ);
            if (!f || f.isDirectory()) { if (f) f.close(); return -1; }
            Buf b;
            if (!b.p) { f.close(); return -1; }
            long total = 0;
            int n;
            while ((n = f.read(b.p, kBuf)) > 0) {
                total += n;
                if ((size_t)total > limit || dst.write(b.p, n) != (size_t)n) { f.close(); return -1; }
            }
            f.close();
            return total;
        }
        NetworkClientSecure client;
        client.setCACertBundle(liriCaStart, liriCaEnd - liriCaStart);
        HTTPClient http;
        http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS); // release assets redirect to githubusercontent
        http.setTimeout(15000);
        if (!http.begin(client, String(kBase) + name)) return -1;
        const int code = http.GET();
        if (code != HTTP_CODE_OK || !strcmp(name, kList)) {
            Serial.printf("[Std] TLS HTTP %d, heap %u, largest %u, stack %u\n", code,
                          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        }
        if (code != HTTP_CODE_OK) {
            Serial.printf("[Std] %s HTTP %d\n", name, code);
            http.end();
            return -1;
        }
        const int len = http.getSize();
        if (len > 0 && (size_t)len > limit) { http.end(); return -1; }
        NetworkClient *s = http.getStreamPtr();
        Buf b;
        if (!b.p) { http.end(); return -1; }
        uint8_t *buf = b.p;
        long total = 0;
        uint32_t last = millis();
        while (http.connected() && (len < 0 || total < len)) {
            const int avail = s->available();
            if (avail <= 0) {
                if (millis() - last > 15000) break;
                delay(5);
                continue;
            }
            const int n = s->readBytes(buf, avail < (int)kBuf ? avail : kBuf);
            total += n;
            last = millis();
            if ((size_t)total > limit || dst.write(buf, n) != (size_t)n) { http.end(); return -1; }
        }
        http.end();
        return (len < 0 || total == len) ? total : -1;
    }
};

struct Result {
    int fetched = 0, updated = 0, same = 0, foreign = 0, failed = 0;
    const char *err = nullptr;
};

Result runList(const UltraStd::List &list, Source &src, bool dry);
Result run(Source &src, bool dry) {
    Result r;
    if (!sdcardMounted && !setupSdCard()) { r.err = "SD fehlt"; return r; }
    if (!src.dir.length() && WiFi.status() != WL_CONNECTED) { r.err = "WLAN fehlt"; return r; }
    // 1. list
    SD.mkdir("/LiriSpark");
    const String listTmp = "/LiriSpark/liste.part";
    SD.remove(listTmp);
    File lf = SD.open(listTmp, FILE_WRITE);
    if (!lf) { r.err = "SD schreibt nicht"; return r; }
    const long ln = src.get(kList, lf, kMaxList);
    lf.close();
    String text;
    if (ln > 0) {
        File f = SD.open(listTmp, FILE_READ);
        if (f) { text = f.readString(); f.close(); }
    }
    SD.remove(listTmp);
    if (ln <= 0) { r.err = src.dir.length() ? "Liste fehlt" : "Download fehlgeschlagen"; return r; }
    void *mem = heap_caps_malloc(sizeof(UltraStd::List), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    rec = (Rec *)heap_caps_malloc(sizeof(Rec) * kMaxRec, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem || !rec) { heap_caps_free(mem); heap_caps_free(rec); rec = nullptr; r.err = "Speicher knapp"; return r; }
    UltraStd::List &list = *new (mem) UltraStd::List(UltraStd::parse(text.c_str(), text.length()));
    text = String();
    r = runList(list, src, dry);
    heap_caps_free(mem);
    heap_caps_free(rec);
    rec = nullptr;
    return r;
}
Result runList(const UltraStd::List &list, Source &src, bool dry) {
    Result r;
    if (list.err) { r.err = list.err; return r; }
    recLoad();
    bool recChanged = false;
    for (int i = 0; i < list.n; ++i) {
        const UltraStd::Entry &e = list.e[i];
        const String dir = String("/LiriSpark/") + e.folder;
        const String rel = String(e.folder) + "/" + e.name;
        const String path = dir + "/" + e.name;
        char have[65];
        shaFile(path, have);
        const UltraStd::Action a = UltraStd::decide(e, have, recGet(rel));
        static const char *names[] = {"gleich", "neu", "aktualisieren", "fremd, bleibt"};
        Serial.printf("[Std] %s %s\n", rel.c_str(), names[a]);
        if (a == UltraStd::Keep) {
            ++r.same;
            if (strcmp(recGet(rel), e.sha)) { recSet(rel, e.sha); recChanged = true; }
            continue;
        }
        if (a == UltraStd::Foreign) { ++r.foreign; continue; }
        if (dry) { a == UltraStd::Fetch ? ++r.fetched : ++r.updated; continue; }
        if ((SD.totalBytes() - SD.usedBytes()) < e.size + 65536ULL) { ++r.failed; Serial.println("[Std] SD voll"); continue; }
        SD.mkdir(dir);
        const String part = path + ".part";
        SD.remove(part);
        File out = SD.open(part, FILE_WRITE);
        if (!out) { ++r.failed; continue; }
        const String asset = String(e.folder) + "_" + e.name; // release assets are flat: start_x.jpg
        const long got = src.get(asset.c_str(), out, e.size);
        out.close();
        char sha[65];
        uint32_t size = 0;
        const bool ok = got == (long)e.size && shaFile(part, sha, &size) && size == e.size && !strcmp(sha, e.sha);
        if (!ok) {
            SD.remove(part);
            ++r.failed;
            Serial.printf("[Std] %s Prüfung fehlgeschlagen (%ld B)\n", rel.c_str(), got);
            continue;
        }
        // Re-check right before replacing: the old file must still be ours/unchanged.
        if (a == UltraStd::Update) {
            char again[65];
            shaFile(path, again);
            if (strcmp(again, have) || !SD.remove(path)) { SD.remove(part); ++r.failed; continue; }
        }
        if (!SD.rename(part, path)) { SD.remove(part); ++r.failed; continue; }
        recSet(rel, e.sha);
        recChanged = true;
        a == UltraStd::Fetch ? ++r.fetched : ++r.updated;
    }
    if (recChanged && !recSave()) r.err = "Liste nicht gespeichert";
    return r;
}
// TLS and SD work need more stack than the serial/UI tasks have: run in an own
// task (12 KB internal RAM, only while loading) and wait for it.
struct Work {
    Source src;
    bool dry = false;
    Result r;
    SemaphoreHandle_t done = nullptr;
};
void worker(void *arg) {
    Work *w = (Work *)arg;
    const bool online = !w->src.dir.length() && WiFi.status() == WL_CONNECTED;
    if (online) {
        tlsOwner.store(xTaskGetCurrentTaskHandle());
        mbedtls_platform_set_calloc_free(pictureTlsAlloc, MBEDTLS_PLATFORM_STD_FREE);
    }
    w->r = run(w->src, w->dry);
    if (online) {
        mbedtls_platform_set_calloc_free(MBEDTLS_PLATFORM_STD_CALLOC, MBEDTLS_PLATFORM_STD_FREE);
        tlsOwner.store(nullptr);
    }
    xSemaphoreGive(w->done);
    vTaskDelete(nullptr);
}
Result runTask(Source &src, bool dry) {
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    if (busy.test_and_set()) { Result r; r.err = "Ladevorgang aktiv"; return r; }
    struct Unlock {
        ~Unlock() { busy.clear(); }
    } unlock;
    Work w;
    w.src = src;
    w.dry = dry;
    w.done = xSemaphoreCreateBinary();
    if (!w.done) { w.r.err = "Speicher knapp"; return w.r; }
    if (xTaskCreatePinnedToCore(worker, "LiriStd", 12288, &w, 1, nullptr, 1) != pdPASS) {
        vSemaphoreDelete(w.done);
        w.r.err = "Speicher knapp";
        return w.r;
    }
    xSemaphoreTake(w.done, portMAX_DELAY);
    vSemaphoreDelete(w.done);
    return w.r;
}
String summary(const Result &r, bool dry) {
    if (r.err && !r.fetched && !r.updated && !r.same) return r.err;
    String s = String(dry ? "Plan: neu " : "neu ") + r.fetched + ", aktualisiert " + r.updated + ", gleich " + r.same;
    if (r.foreign) s += ", fremd " + String(r.foreign) + " (unverändert)";
    if (r.failed) s += ", Fehler " + String(r.failed);
    if (r.err) s += ", " + String(r.err);
    return s;
}
} // namespace

// Menu entry (System -> Startbild / Hintergrund -> Standardbilder laden).
void ultraStdMenu() {
    if (WiFi.status() != WL_CONNECTED) { displayError("Erst WLAN verbinden", true); return; }
    displayInfo("Lade Standardbilder ...", false);
    Source src;
    const Result r = runTask(src, false);
    const String s = summary(r, false);
    Serial.println("[Std] " + s);
    if (r.err || r.failed) displayError(s, true);
    else displayInfo(s, true);
}
// USB test: "nav std:plan" / "nav std:load" (network), "nav std:plan=<sd dir>" /
// "nav std:load=<sd dir>" (offline: liste.txt and <folder>_<name> from that SD folder).
void ultraStdUsb(const String &arg) {
    const int eq = arg.indexOf('=');
    const String what = eq > 0 ? arg.substring(0, eq) : arg;
    Source src;
    if (eq > 0) src.dir = arg.substring(eq + 1);
    if ((what != "plan" && what != "load") || (eq > 0 && !src.dir.startsWith("/"))) {
        Serial.println("[Std] use std:plan|std:load[=/sd/folder]");
        return;
    }
    const bool dry = what == "plan";
    const uint32_t t0 = millis();
    const Result r = runTask(src, dry);
    Serial.printf("[Std] %s (%lu ms)\n", summary(r, dry).c_str(), (unsigned long)(millis() - t0));
}
#endif
