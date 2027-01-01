// Videoplayer «Medien › Videos» (E3, 22.12.2026, Auftrag V3; neu gebaut 25.12.2026 V1/V2).
// Unterstützt: AVI mit MJPEG-Bildern (höchstens 512 x 512) und Tonspur PCM 16 bit. Das Bild füllt den Schirm
// (ganz sichtbar, höchstens 2-fach vergrössert) und dreht mit der Uhr (ultra_scale.h, ultra_tilt.h).
// MP4/H.264 & Co.: nicht dekodierbar -> Meldung. Umwandlung: medien/video_fuer_uhr.py bzw. Webseite der Uhr.
// Weg eines Bildes: Kern 0 liest das nächste Bild voraus und dekodiert die unteren Zeilen, Kern 1 die
// oberen (Schnitt an einer JPEG-Wiederanlaufmarke, wandert zum Gleichstand beider Kerne); jedes fertige
// Stück wird gedreht und vergrössert und geht per DMA direkt ans Panel. Die Steuerung wird beim Senden eingemischt
// (ultra_veil.h). Nur bei Pause liegt das Bild im Canvas. Der Ton ist die Uhr, Bilder folgen ihm.
// Bedienung: X oben rechts oder BOOT schliesst · Tap zeigt die Steuerung, Tap neben die Knöpfe blendet sie aus; darin Mitte = Pause/Weiter,
// links/rechts daneben = 10 s, Balken unten antippen oder ziehen = springen, oben links Ton aus/ein ·
// überall waagrecht wischen = spulen (ganze Breite = 60 s bzw. ganzes Video), senkrecht = Lautstärke (über 100 % = lauter als die Datei) ·
// Steuerung blendet beim Abspielen nach 4 s aus, bei Pause bleibt sie.
// Weiterschauen: Filme ab 5 min gehen dort weiter, wo man war (NVS, ultra_resume.h); «Von vorne» in der
// Steuerung beginnt neu. NVS nicht lesbar/schreibbar -> Film beginnt wie früher am Anfang.
// Ausfall: Datei ohne Marken oder kein Platz für den 2. Dekoder -> ein Kern dekodiert; kein Platz für die
// Streifen -> Canvas; kein Ton möglich -> stumm; Dekodieren zu langsam -> Bilder werden übersprungen;
// SD gezogen -> Meldung, Player schliesst, alles wird freigegeben; Bewegungssensor fehlt -> Bild bleibt, wie es ist.

#include "jpeg_decoder.h" // esp_jpeg (framework, ROM TJpgDec of the ESP32-S3): fallback decoder
#include <JPEGDEC.h>         // bitbank2 JPEGDEC (SIMD on the S3, also 4:4:4): ~3x faster than the ROM decoder
#include <new>
#include <databus/Arduino_ESP32QSPI.h>
#include <driver/spi_master.h>
#include <fcntl.h>
#include <unistd.h>
#include "ultra_avi.h"       // frame table: OpenDML indx (> 1 GB), idx1, scan; PCM track
#include "ultra_jsplit.h"    // one JPEG -> two parts for two cores
#include "ultra_scale.h"     // turn and scale
#include "ultra_vsound.inc"
#include "ultra_resume.h"
extern uint32_t ultraSdHz;   // sd_functions.cpp
extern void ultraRotate(int r);                      // settings.cpp
extern int ultraTiltOpen(int now, bool upside);      // ultra_raise.inc
extern void ultraTiltLoad(), ultraTiltClose();
extern int ultraTiltSide(int now, bool upside);
volatile bool ultraVideoLook = false;                // test «nav vlook:1»

namespace UltraVideo {
constexpr int kBarY = 72;       // progress bar: distance of its middle to the bottom edge
constexpr int kBarX = 36;       // track and knob from here to W - 36
constexpr int kSide = 104;      // distance of the +-10 s buttons to the middle
constexpr uint32_t kJumpMs = 10000;
using Avi = UltraAvi::Avi;
void aviFree(Avi &a) { UltraAvi::release(a, psFree); }
Avi aviOpen(File &f) { return UltraAvi::open(f, psAlloc, psFree, (uint32_t)UltraPics::kMaxSide); }
// ---- JPEGDEC (18 kB each; the first one in internal RAM if there is room, the second one only there) ----
struct Dec {
    JPEGDEC *jd = nullptr;
    UltraJSplit::Part *part = nullptr; // PSRAM, both parts in one block
    UltraScale::Band band;   // edges kept for scaling
    void *bandMem = nullptr;
    int from = 0;            // first picture row to show (rows above only feed the scaler)
    bool ok = false;
    uint32_t us = 0, waitUs = 0; // measured: decoding, of that waiting for a free stripe
};
Dec dec[2];                  // [0] main task, [1] helper on core 0
JPEGDEC *&jd = dec[0].jd;
bool jdNew(Dec &d, bool internalOnly) {
    if (!dec[0].part) {
        dec[0].part = (UltraJSplit::Part *)heap_caps_calloc(2, sizeof(UltraJSplit::Part), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!dec[0].part) return false;
        dec[1].part = dec[0].part + 1;
    }
    if (d.jd) return true;
    const size_t n = sizeof(JPEGDEC);
    void *m = nullptr;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > n + 64 &&
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > n + (internalOnly ? 25000 : 22000)) // tasks and sound still follow
        m = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!m && !internalOnly) m = heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m) return false;
    d.jd = new (m) JPEGDEC();
    static bool checked = false; // once per boot: vector IDCT against the C code, off if they differ
    if (!checked) {
        checked = true;
        uint32_t c = 0, v = 0;
        const int diff = d.jd->checkIDCT(&c, &v);
        Serial.printf("[Video] vector idct: diff=%d %s, cycles C=%u vector=%u\n", diff, diff >= 0 && diff <= 2 ? "on" : "off", (unsigned)c, (unsigned)v);
    }
    return true;
}
bool jdReady() { return jdNew(dec[0], false); }
void jdFree() {
    for (Dec &d : dec) if (d.jd) { d.jd->~JPEGDEC(); heap_caps_free(d.jd); d.jd = nullptr; }
    if (dec[0].part) heap_caps_free(dec[0].part);
    dec[0].part = dec[1].part = nullptr;
}
uint16_t *jdDst = nullptr; int jdW = 0, jdH = 0; // target of jdToBuf
int jdToBuf(JPEGDRAW *p) {
    for (int y = 0; y < p->iHeight && p->y + y < jdH; ++y) {
        const int n = min(p->iWidth, jdW - p->x);
        if (n > 0) memcpy(jdDst + (size_t)(p->y + y) * jdW + p->x, p->pPixels + (size_t)y * p->iWidth, n * 2);
    }
    return 1;
}
// The file without the stdio layer of File (that copies everything through 4 kB pieces): whole sectors
// go straight from the card into the buffer.
struct Src {
    int fd = -1;
    static uint32_t lead(uint32_t at) { return at & 511; }
    bool open(const String &path) { close(); fd = ::open((String("/sd") + path).c_str(), O_RDONLY); return fd >= 0; }
    void close() { if (fd >= 0) ::close(fd); fd = -1; }
    bool read(uint32_t at, uint8_t *to, uint32_t n) const {
        return fd >= 0 && ::lseek(fd, (off_t)at, SEEK_SET) == (off_t)at && ::read(fd, to, n) == (ssize_t)n;
    }
    // [at, at + n) ends up at to + lead(at); `to` needs n + 1024 bytes
    bool sectors(uint32_t at, uint8_t *to, uint32_t n) const {
        const uint32_t from = at & ~511u, len = (lead(at) + n + 511) & ~511u;
        if (fd < 0 || ::lseek(fd, (off_t)from, SEEK_SET) != (off_t)from) return false;
        return ::read(fd, to, len) >= (ssize_t)(lead(at) + n); // short only at the end of the file
    }
};
Src src;
// The sound has its own file position: FAT32 can only walk forward through a file, going back means
// starting over at its first cluster. Picture and sound taking turns on one position would do that
// for every frame, and near the end of a 2 GB film each time costs hundreds of FAT sectors.
Src srcSound;
// ---- direct panel output ----
// The QSPI library waits for every transfer with the CPU. Stripes are sent with the same device handle
// as interrupt transfers instead: the sender sleeps while the DMA works, both cores stay free.
template <typename Tag, typename Tag::type M> struct Reach { friend typename Tag::type reach(Tag) { return M; } };
struct BusHandle { typedef spi_device_handle_t Arduino_ESP32QSPI::*type; friend type reach(BusHandle); };
template struct Reach<BusHandle, &Arduino_ESP32QSPI::_handle>;

struct Stripe { int16_t x, y, w, h; uint16_t *px; };
constexpr int kSlots = 6, kSlotRows = 16;   // a stripe is one piece of JPEGDEC (2048 px), turned and scaled
constexpr uint32_t kNone = UINT32_MAX;
struct Job { bool dec; uint32_t want; uint8_t *to; uint32_t sound; bool quit; };
struct Fast {
    uint16_t *slot[kSlots] = {};
    int slots = 0;
    QueueHandle_t stripeQ = nullptr, slotQ = nullptr, jobQ = nullptr;
    SemaphoreHandle_t decDone = nullptr, jobDone = nullptr;
    TaskHandle_t send = nullptr, help = nullptr, owner = nullptr;
    spi_device_handle_t spi = nullptr;
    int W = 0, H = 0;
    int slotPx = 0;
    int lineCap = 0;
    int w = 0, h = 0;                   // decoded picture
    UltraScale::Fit fit;                // where it goes on the (turned) screen, all even
    bool plain = true;                  // shown 1:1
    UltraScale::Axis ax, ay;
    UltraScale::Turn turn;
    const Avi *a = nullptr;
    bool jobOut = false;                // helper has work
    volatile bool readOk = false;
    volatile uint32_t helpUs = 0, readUs = 0, reads = 0;
    int row = 0;                        // first MCU row of the helper
    uint32_t two = 0, one = 0;          // frames decoded by two cores / one core
    volatile uint32_t sendErr = 0;
};
Fast fast;
void sendStripe(const Stripe &c) {
    auto *out = static_cast<Arduino_TFT *>(tft.outputDriver());
    if (!out) return;
    GuitionCanvasGuard g(false);
    out->startWrite();
    out->writeAddrWindow(c.x, c.y, c.w, c.h);
    spi_transaction_ext_t t = {};
    t.base.flags = SPI_TRANS_MODE_QIO;
    t.base.cmd = 0x32; t.base.addr = 0x003C00; // as Arduino_ESP32QSPI::writeBytes()
    t.base.tx_buffer = c.px;
    t.base.length = (size_t)c.w * c.h * 16;
    static_assert(TFT_CS >= 32, "chip select in the second GPIO bank");
    REG_WRITE(GPIO_OUT1_W1TC_REG, 1UL << (TFT_CS - 32));
    if (spi_device_transmit(fast.spi, &t.base) != ESP_OK) fast.sendErr = fast.sendErr + 1;
    REG_WRITE(GPIO_OUT1_W1TS_REG, 1UL << (TFT_CS - 32));
    out->endWrite();
    if (ultraVideoLook) { // test: the canvas lies like the panel
        auto *cv = static_cast<Arduino_Canvas *>(tft.native());
        uint16_t *fb = cv ? cv->getFramebuffer() : nullptr;
        for (int y = 0; fb && y < c.h; ++y)
            for (int x = 0; x < c.w; ++x) fb[(size_t)(c.y + y) * fast.turn.PW + c.x + x] = UltraScale::swap16(c.px[(size_t)y * c.w + x]);
    }
}
void sendTask(void *) {
    for (;;) {
        Stripe c;
        if (xQueueReceive(fast.stripeQ, &c, portMAX_DELAY) != pdTRUE) continue;
        if (c.w <= 0) break;
        sendStripe(c);
        int k = 0;
        while (k < fast.slots - 1 && fast.slot[k] != c.px) k++;
        xQueueSend(fast.slotQ, &k, portMAX_DELAY);
    }
    xTaskNotifyGive(fast.owner);
    vTaskDelete(nullptr);
}
// JPEGDEC delivers a row of MCUs in pieces: turn and scale each one, mix the controls in, queue it
int fastStripe(JPEGDRAW *p) {
    Dec &d = *(Dec *)p->pUser;
    const int y = d.part->y0 + p->y, ph = min(p->iHeight, fast.h - y), px = p->x, pw = min(p->iWidthUsed, fast.w - px);
    if (ph <= 0 || pw <= 0) return 1;
    int x0, x1, y0, y1;
    if (fast.plain) { x0 = px; x1 = min(px + pw, fast.fit.w); y0 = y; y1 = min(y + ph, fast.fit.h); }
    else d.band.range(px, pw, y, ph, x0, x1, y0, y1);
    if (y >= d.from && x1 > x0 && y1 > y0) {
        if ((x1 - x0) * (y1 - y0) > fast.slotPx || (!fast.plain && x1 - x0 > fast.lineCap)) return 0;
        int k = -1;
        const int64_t t = esp_timer_get_time();
        if (xQueueReceive(fast.slotQ, &k, pdMS_TO_TICKS(500)) != pdTRUE) return 0;
        d.waitUs += (uint32_t)(esp_timer_get_time() - t);
        uint16_t *s = fast.slot[k];
        const auto w = fast.turn.win(fast.fit.x + x0, fast.fit.y + y0, x1 - x0, y1 - y0);
        if (fast.plain) UltraScale::copy(p->pPixels, p->iWidth, x1 - x0, y1 - y0, s, w);
        else d.band.draw(p->pPixels, p->iWidth, px, pw, y, ph, x0, x1, y0, y1, s, w, true);
        const Stripe c{(int16_t)w.x, (int16_t)w.y, (int16_t)w.w, (int16_t)w.h, s};
        UltraVeil::mix(s, c.x, c.y, c.w, c.h);
        xQueueSend(fast.stripeQ, &c, portMAX_DELAY);
    }
    if (!fast.plain) d.band.keep(p->pPixels, p->iWidth, px, pw, ph);
    return 1;
}
int32_t partRead(JPEGFILE *f, uint8_t *b, int32_t n) {
    n = ((const UltraJSplit::Part *)f->fHandle)->read(f->iPos, b, n);
    f->iPos += n;
    return n;
}
int32_t partSeek(JPEGFILE *f, int32_t p) { return f->iPos = p; }
bool runDec(Dec &d) {
    if (!fast.plain) d.band.set(fast.ax, fast.ay);
    const int64_t t0 = esp_timer_get_time();
    bool ok = d.jd->open(d.part, d.part->size(), nullptr, partRead, partSeek, fastStripe) == 1;
    if (ok) {
        d.jd->setUserPointer(&d);
        d.jd->setPixelType(fast.plain ? RGB565_BIG_ENDIAN : RGB565_LITTLE_ENDIAN);
        ok = d.jd->decode(0, 0, 0) == 1;
    }
    d.us += (uint32_t)(esp_timer_get_time() - t0);
    return ok;
}
// also used without direct output (needs src and fast.a only)
bool readFrame(uint32_t n, uint8_t *to) {
    const int64_t t = esp_timer_get_time();
    const bool ok = src.sectors(fast.a->off[n], to, fast.a->len[n]);
    fast.readUs = fast.readUs + (uint32_t)(esp_timer_get_time() - t);
    fast.reads = fast.reads + 1;
    return ok;
}
void helpTask(void *) {
    for (;;) {
        Job j;
        if (xQueueReceive(fast.jobQ, &j, portMAX_DELAY) != pdTRUE) continue;
        if (j.quit) break;
        const int64_t t = esp_timer_get_time();
        if (j.dec) { dec[1].ok = runDec(dec[1]); xSemaphoreGive(fast.decDone); }
        if (j.want != kNone) fast.readOk = readFrame(j.want, j.to);
        if (j.sound) UltraVSound::fill(srcSound, *fast.a, j.sound);
        fast.helpUs = (uint32_t)(esp_timer_get_time() - t);
        xSemaphoreGive(fast.jobDone);
    }
    xTaskNotifyGive(fast.owner);
    vTaskDelete(nullptr);
}
// afterwards the file and the read buffers belong to the caller again
void waitJob() {
    if (!fast.jobOut) return;
    xSemaphoreTake(fast.jobDone, portMAX_DELAY);
    fast.jobOut = false;
}
// wait until every queued stripe is on the panel
void fastDrain() {
    if (!fast.send) return;
    int k;
    for (int got = 0; got < fast.slots; ++got) if (xQueueReceive(fast.slotQ, &k, pdMS_TO_TICKS(500)) != pdTRUE) break;
    for (int i = 0; i < fast.slots; ++i) xQueueSend(fast.slotQ, &i, 0);
}
void fastStop() {
    waitJob();
    fast.owner = xTaskGetCurrentTaskHandle();
    if (fast.help) {
        const Job j{false, kNone, nullptr, 0, true};
        xQueueSend(fast.jobQ, &j, portMAX_DELAY);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
        fast.help = nullptr;
    }
    if (fast.send) {
        const Stripe q{0, 0, 0, 0, nullptr};
        xQueueSend(fast.stripeQ, &q, portMAX_DELAY);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
        fast.send = nullptr;
    }
    for (auto &s : fast.slot) if (s) { heap_caps_free(s); s = nullptr; }
    fast.slots = 0;
    for (Dec &d : dec) if (d.bandMem) { heap_caps_free(d.bandMem); d.bandMem = nullptr; }
    for (QueueHandle_t *q : {&fast.stripeQ, &fast.slotQ, &fast.jobQ}) if (*q) { vQueueDelete(*q); *q = nullptr; }
    for (SemaphoreHandle_t *q : {&fast.decDone, &fast.jobDone}) if (*q) { vSemaphoreDelete(*q); *q = nullptr; }
}
// place of the picture for rotation `rot`; needs no memory (nothing may be decoding)
void fastFit(int W, int H, int rot) {
    fast.W = W; fast.H = H;
    fast.turn = UltraScale::Turn{(rot + 1) & 3, min(W, H), max(W, H)}; // canvas and panel: portrait = rotation 3
    fast.fit = UltraScale::fit(fast.w, fast.h, W, H);
    fast.plain = fast.fit.w == (fast.w & ~1) && fast.fit.h == (fast.h & ~1);
    fast.ax.set(fast.w, fast.fit.w); fast.ay.set(fast.h, fast.fit.h);
}
bool bandNew(Dec &d) {
    void *m = heap_caps_malloc(UltraScale::Band::bytes(fast.w, fast.lineCap), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!m) return false;
    d.bandMem = m;
    d.band.attach(m, fast.w, fast.lineCap);
    return true;
}
// false = no room (internal RAM): the player keeps using the canvas for every frame
bool fastStart(const Avi &a, int W, int H, int rot) {
    fast = Fast{};
    fast.a = &a;
    fast.w = a.w; fast.h = a.h;
    fast.owner = xTaskGetCurrentTaskHandle();
    static_assert(TFT_DATABUS_N == 1, "the panel hangs off Arduino_ESP32QSPI");
    auto *bus = static_cast<Arduino_ESP32QSPI *>(tft.dataBus());
    fast.spi = bus ? bus->*reach(BusHandle{}) : nullptr;
    if (!fast.spi) return false;
    fast.slotPx = 2048;
    for (int side = 0; side < 2; ++side) { // room for both positions, turning later allocates nothing
        fastFit(side ? H : W, side ? W : H, rot);
        if (fast.plain) continue;
        for (int mcu : {16, 8}) {
            fast.slotPx = max(fast.slotPx, UltraScale::maxPiece(fast.ax, fast.ay, 2048 / mcu, mcu));
            fast.lineCap = max(fast.lineCap, UltraScale::maxWidth(fast.ax, 2048 / mcu));
        }
    }
    fastFit(W, H, rot);
    fast.slots = constrain(16000 / fast.slotPx, 3, kSlots);
    for (int i = 0; i < fast.slots; ++i)
        if (!(fast.slot[i] = (uint16_t *)heap_caps_aligned_alloc(16, (size_t)fast.slotPx * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA))) { fastStop(); return false; }
    fast.stripeQ = xQueueCreate(kSlots + 1, sizeof(Stripe));
    fast.slotQ = xQueueCreate(kSlots, sizeof(int));
    if (!fast.stripeQ || !fast.slotQ || !jdReady() || !bandNew(dec[0])) { fastStop(); return false; }
    // before the small blocks: the second decoder needs 18 kB in one piece
    if (jdNew(dec[1], true) && !bandNew(dec[1])) { dec[1].jd->~JPEGDEC(); heap_caps_free(dec[1].jd); dec[1].jd = nullptr; }
    for (int i = 0; i < fast.slots; ++i) xQueueSend(fast.slotQ, &i, 0);
    if (xTaskCreatePinnedToCore(sendTask, "vsend", 3072, nullptr, 6, &fast.send, 0) != pdPASS) { fast.send = nullptr; fastStop(); return false; }
    // helper: reads ahead; with a second decoder it also takes the lower rows
    fast.jobQ = xQueueCreate(1, sizeof(Job));
    fast.decDone = xSemaphoreCreateBinary();
    fast.jobDone = xSemaphoreCreateBinary();
    if (fast.jobQ && fast.decDone && fast.jobDone &&
        xTaskCreatePinnedToCore(helpTask, "vhelp", 5120, nullptr, 3, &fast.help, 0) == pdPASS) return true;
    fast.help = nullptr;
    return true;
}
// black box with the controls mixed in (everything around the picture)
void blackBox(int x, int y, int w, int h) {
    if (w <= 0) return;
    const int rows = min((int)kSlotRows, fast.slotPx / w) & ~1;
    for (int k; h > 0; y += rows, h -= rows) {
        if (xQueueReceive(fast.slotQ, &k, pdMS_TO_TICKS(500)) != pdTRUE) return;
        const auto t = fast.turn.win(x, y, w, min(h, rows));
        const Stripe c{(int16_t)t.x, (int16_t)t.y, (int16_t)t.w, (int16_t)t.h, fast.slot[k]};
        memset(c.px, 0, (size_t)c.w * c.h * 2);
        UltraVeil::mix(c.px, c.x, c.y, c.w, c.h);
        xQueueSend(fast.stripeQ, &c, portMAX_DELAY);
    }
}
void border(int from, int to) {
    from = max(0, from & ~1); to = min(fast.H, (to + 1) & ~1);
    const int px = fast.fit.x, pr = px + fast.fit.w, py = fast.fit.y, pe = py + fast.fit.h;
    blackBox(0, from, fast.W, min(to, py) - from);
    blackBox(0, max(from, pe), fast.W, to - max(from, pe));
    const int a = max(from, py), b = min(to, pe);
    blackBox(0, a, px, b - a);
    blackBox(pr, a, fast.W - pr, b - a);
}
// One frame straight to the panel while the helper reads frame `want` into `to` and up to `sound` bytes
// of the track. false = not decodable with JPEGDEC (caller uses the canvas path).
bool fastFrame(const uint8_t *d, uint32_t n, uint32_t want, uint8_t *to, uint32_t sound) {
    UltraJSplit::Head hd;
    if (!UltraJSplit::parse(d, n, hd) || hd.len > UltraJSplit::kMaxHead || hd.mcuH > kSlotRows) return false;
    if (hd.w != fast.w || hd.h != fast.h) return false; // not the size the file promised
    if (fast.row < 2 || fast.row > hd.rows - 2) fast.row = max(1, hd.rows * 3 / 5);
    const bool two = fast.help && dec[1].jd && hd.rows >= 6 && UltraJSplit::split(d, n, hd, fast.row, *dec[0].part, *dec[1].part, fast.plain ? 0 : 1);
    if (!two) dec[0].part->set(d, hd, hd.len, n, 0, hd.h);
    dec[1].from = fast.row * hd.mcuH;
    if (fast.help) {
        const Job j{two, want, to, sound, false};
        fast.readOk = false;
        fast.jobOut = xQueueSend(fast.jobQ, &j, portMAX_DELAY) == pdTRUE;
    }
    const uint32_t other = fast.helpUs; // previous frame, incl. reading
    const int64_t t = esp_timer_get_time();
    bool ok = runDec(dec[0]);
    const uint32_t mine = (uint32_t)(esp_timer_get_time() - t);
    if (two) {
        xSemaphoreTake(fast.decDone, portMAX_DELAY);
        ok = ok && dec[1].ok;
        // move the cut until both cores are busy for the same time
        if (other > mine + 1500 && fast.row < hd.rows - 2) fast.row++;
        else if (mine > other + 1500 && fast.row > 2) fast.row--;
        fast.two++;
    } else fast.one++;
    canvasPanelChanged(); // the panel no longer shows the canvas: next canvas flush is a full one
    return ok;
}
// One frame into a reused PSRAM buffer (img.px points into it, never freed per frame).
struct Frames {
    uint16_t *px = nullptr; size_t cap = 0;
    uint8_t *work = nullptr; // TJpgDec scratch, internal RAM
    const char *err = nullptr;
    bool slow = false;
    bool rom = false; // JPEGDEC refused a frame: ROM decoder for the rest of the file
};
constexpr size_t kWork = 4096; // ROM TJpgDec needs ~3.1 kB
bool frameBuf(Frames &fr, size_t need) {
    if (need <= fr.cap) return true;
    if (fr.px) psFree(fr.px);
    fr.px = (uint16_t *)heap_caps_malloc(need * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    fr.cap = fr.px ? need : 0;
    if (!fr.px) fr.err = "Speicher knapp";
    return fr.px != nullptr;
}
// ROM TJpgDec knows baseline 4:2:0 / 4:2:2 only: other frames (e.g. 4:4:4) with JPEGDecoder (slower).
bool decodeSlow(Frames &fr, uint8_t *data, uint32_t n, UltraPics::Image &img) {
    UltraPics::Image t = UltraPics::decode(JpegDec, data, n, UltraPics::kMaxSide, UltraPics::kMaxSide, psAlloc, psFree);
    if (!t.px) { fr.err = t.err ? t.err : "JPG-Fehler"; return false; }
    if (!fr.slow) { fr.slow = true; Serial.println("[Video] frames need the slow decoder (convert with -pix_fmt yuvj420p)"); }
    const bool ok = frameBuf(fr, (size_t)t.w * t.h);
    if (ok) {
        memcpy(fr.px, t.px, (size_t)t.w * t.h * 2);
        img.px = fr.px; img.w = t.w; img.h = t.h; img.err = nullptr;
    }
    psFree(t.px);
    return ok;
}
bool decodeFrame(Frames &fr, uint8_t *data, uint32_t n, UltraPics::Image &img) {
    if (fr.slow) return decodeSlow(fr, data, n, img); // same encoder for the whole file
    if (!fr.rom && jdReady() && jd->openRAM(data, (int)n, jdToBuf)) {
        const int w = jd->getWidth(), h = jd->getHeight();
        bool ok = w > 0 && h > 0 && w <= UltraPics::kMaxSide && h <= UltraPics::kMaxSide && frameBuf(fr, (size_t)w * h);
        if (ok) {
            jdDst = fr.px; jdW = w; jdH = h;
            jd->setPixelType(RGB565_LITTLE_ENDIAN);
            ok = jd->decode(0, 0, 0);
        }
        jd->close();
        if (ok) { img.px = fr.px; img.w = w; img.h = h; img.err = nullptr; return true; }
        if (!fr.rom) { fr.rom = true; Serial.println("[Video] JPEGDEC failed: ROM decoder"); }
    }
    esp_jpeg_image_cfg_t cfg = {};
    cfg.indata = data; cfg.indata_size = n;
    cfg.out_format = JPEG_IMAGE_FORMAT_RGB565; cfg.out_scale = JPEG_IMAGE_SCALE_0;
    esp_jpeg_image_output_t info = {};
    if (esp_jpeg_get_image_info(&cfg, &info) != ESP_OK || !info.width || !info.height) return decodeSlow(fr, data, n, img);
    if (info.width > UltraPics::kMaxSide || info.height > UltraPics::kMaxSide) { fr.err = "Video zu gross"; return false; }
    const size_t need = (size_t)info.width * info.height;
    if (!frameBuf(fr, need)) return false;
    if (!fr.work) fr.work = (uint8_t *)heap_caps_malloc(kWork, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    esp_jpeg_image_cfg_t dc = {};
    dc.indata = data; dc.indata_size = n;
    dc.outbuf = (uint8_t *)fr.px; dc.outbuf_size = need * 2;
    dc.out_format = JPEG_IMAGE_FORMAT_RGB565; dc.out_scale = JPEG_IMAGE_SCALE_0;
    dc.flags.swap_color_bytes = 0;
    if (fr.work) { dc.advanced.working_buffer = fr.work; dc.advanced.working_buffer_size = kWork; }
    esp_jpeg_image_output_t out = {};
    if (esp_jpeg_decode(&dc, &out) != ESP_OK) return decodeSlow(fr, data, n, img);
    img.px = fr.px; img.w = out.width; img.h = out.height; img.err = nullptr;
    return true;
}
// the same picture as fastFrame() shows, for the canvas (pause, fallback)
struct Still { uint16_t *px = nullptr; size_t cap = 0; };
UltraPics::Image fitted(Still &st, const UltraPics::Image &img, int W, int H) {
    if (!img.px) return img;
    const auto f = UltraScale::fit(img.w, img.h, W, H);
    if (f.w == (img.w & ~1) && f.h == (img.h & ~1)) return img;
    const size_t need = ((size_t)f.w * f.h * 2 + 15) & ~(size_t)15, room = need + UltraScale::Band::bytes(img.w, f.w);
    if (st.cap < room) {
        if (st.px) psFree(st.px);
        st.px = (uint16_t *)heap_caps_malloc(room, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        st.cap = st.px ? room : 0;
        if (!st.px) return img; // unscaled instead of nothing
    }
    UltraScale::Axis x, y;
    x.set(img.w, f.w); y.set(img.h, f.h);
    UltraScale::Band b;
    b.attach((uint8_t *)st.px + need, img.w, f.w);
    UltraScale::whole(b, img.px, x, y, st.px);
    UltraPics::Image o = img;
    o.px = st.px; o.w = f.w; o.h = f.h;
    return o;
}
void fmtTime(char *b, size_t n, uint32_t ms) {
    const uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(b, n, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else snprintf(b, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}
UltraOv::Box barZone(int W, int H) { return {24, H - 98, W - 48, 52}; } // tap / drag, below the time
// time and bar (the only parts that change while playing)
constexpr int kBarTop = 144, kBarEnd = 44; // rows H - 144 .. H - 44
void drawBar(int W, int H, uint32_t posMs, uint32_t durMs) {
    using namespace UltraOv;
    char a[12], b[12], t[40];
    fmtTime(a, sizeof(a), posMs);
    fmtTime(b, sizeof(b), durMs);
    if (durMs) snprintf(t, sizeof(t), "%s / %s", a, b);
    else snprintf(t, sizeof(t), "%s", a); // length unknown: running time only, no bar
    const Box p{(W - textW(t) - 32) / 2, H - 140, textW(t) + 32, 40};
    pill(p);
    label(p, t);
    if (!durMs) return;
    const int lx = kBarX, lw = W - 2 * lx, ly = H - kBarY;
    const int done = (int)((uint64_t)lw * min(posMs, durMs) / durMs);
    pill({lx - 12, ly - 12, lw + 24, 24});
    pill({lx, ly - 3, lw, 6}, 0xFFFF, 90);
    if (done > 6) pill({lx, ly - 3, done, 6}, 0xFFFF, 255);
    pill({lx + done - 9, ly - 9, 18, 18}, 0xFFFF, 255);
}
// sound: place, height and ground of the counter in the picture viewer; tap = off/on
UltraOv::Box soundBox() { return {UltraOv::kSideX, UltraOv::kTop, 112, UltraOv::kBtn}; }
void drawSound() {
    using namespace UltraOv;
    const Box b = soundBox();
    pill(b);
    const float x = b.x + 18, y = b.y + b.h / 2.f;
    const Pt body[] = {{x, y - 4}, {x + 5, y - 4}, {x + 12, y - 10}, {x + 12, y + 10}, {x + 5, y + 4}, {x, y + 4}};
    poly(body, 6);
    char t[8];
    if (UltraVSound::a.mute || !UltraVSound::a.volume) {
        line(x + 17, y - 5, x + 27, y + 5, 1.5f);
        line(x + 17, y + 5, x + 27, y - 5, 1.5f);
        snprintf(t, sizeof(t), "Aus");
    } else {
        line(x + 17, y - 4, x + 19, y, 1.2f);
        line(x + 19, y, x + 17, y + 4, 1.2f);
        if (UltraVSound::a.volume >= 50) { line(x + 22, y - 8, x + 25, y, 1.2f); line(x + 25, y, x + 22, y + 8, 1.2f); }
        snprintf(t, sizeof(t), "%d %%", (int)UltraVSound::a.volume);
    }
    text(t, (int)x + 34, (int)y, kFontSmall);
}
// «Von vorne» after going on in the middle of a film: upright between play and time, across in the top row
bool offer = false;
constexpr const char *kFromStart = "Von vorne";
UltraOv::Box offerBox(int W, int H) {
    const int w = UltraOv::textW(kFromStart) + 32;
    return {(W - w) / 2, W > H ? UltraOv::kTop : H / 2 + 51, w, UltraOv::kBtn};
}
// ---- «Weiterschauen»: one small blob, newest film first ----
void resumeLoad(UltraResume::List &l) {
    Preferences p;
    l.n = 0;
    if (!p.begin("ultravideo", true)) return; // nothing stored yet
    const size_t n = p.getBytesLength("pos");
    if (n && n <= sizeof(l.e) && n % sizeof(l.e[0]) == 0 && p.getBytes("pos", l.e, n) == n) l.n = n / sizeof(l.e[0]);
    p.end();
}
bool resumeSave(const UltraResume::List &l) {
    Preferences p;
    if (!p.begin("ultravideo", false)) return false;
    const size_t n = l.n * sizeof(l.e[0]);
    const bool ok = n ? p.putBytes("pos", l.e, n) == n : p.remove("pos");
    p.end();
    return ok;
}
// X, sound, big play/pause, +-10 s, time and bar
void drawAll(int W, int H, bool paused, uint32_t posMs, uint32_t durMs) {
    using namespace UltraOv;
    drawClose();
    if (UltraVSound::active()) drawSound();
    const int cx = W / 2, cy = H / 2;
    pill({cx - 40, cy - 40, 80, 80});
    if (paused) tri(cx + 4, cy, 30, 36, 1);                                      // tap = weiter
    else { line(cx - 9, cy - 14, cx - 9, cy + 14, 3.5f); line(cx + 9, cy - 14, cx + 9, cy + 14, 3.5f); }
    for (int d : {-1, 1}) {
        const int x = cx + d * kSide;
        pill({x - 32, cy - 32, 64, 64});
        tri(x + 7.5f, cy - 8, 15, 18, d);
        tri(x - 7.5f, cy - 8, 15, 18, d);
        text("10 s", x - textW("10 s", kFontSmall) / 2, cy + 14, kFontSmall);
    }
    if (offer) { const Box b = offerBox(W, H); pill(b); label(b, kFromStart); }
    drawBar(W, H, posMs, durMs);
}
// still picture with the controls in one push (pause; also the way without direct output)
void drawControls(const UltraPics::Image &img, int W, int H, bool paused, uint32_t posMs, uint32_t durMs) {
    using namespace UltraOv;
    if (!begin(W, H)) { push(img, W, H); return; }
    picture(img.px, img.w, img.h);
    drawAll(W, H, paused, posMs, durMs);
    show();
}
// the same controls as a layer over the running video; barOnly = just the time and the bar
void veilDraw(int W, int H, bool paused, uint32_t posMs, uint32_t durMs, bool barOnly) {
    UltraOv::toVeil = true;
    if (barOnly) { UltraVeil::clear(H - kBarTop, H - kBarEnd); drawBar(W, H, posMs, durMs); }
    else { UltraVeil::clear(0, H); drawAll(W, H, paused, posMs, durMs); }
    UltraOv::toVeil = false;
    UltraVeil::v.on = true;
}
} // namespace UltraVideo

bool ultraVideoPlay(const String &path) {
    using namespace UltraVideo;
    String lower = path;
    lower.toLowerCase();
    if (!lower.endsWith(".avi")) {
        Serial.printf("[Video] unsupported %s\n", path.c_str());
        String ext = lower.substring(lower.lastIndexOf('.') + 1);
        ext.toUpperCase();
        displayError(ext + " kann die Uhr nicht. Über die WebUI hochladen oder am PC mit Medien/Video-Umwandler.html umwandeln", true);
        return false;
    }
    File f = SD.open(path, FILE_READ);
    if (!f) { displayError("Datei fehlt", true); return false; }
    const uint32_t t0 = millis();
    Avi a = aviOpen(f);
    Serial.printf("[Video] open %s %s index=%s frames=%u us=%u %ux%u table=%ums heap=%u\n", path.c_str(), a.err ? a.err : "ok",
                  a.index, (unsigned)a.frames, (unsigned)a.usPerFrame, (unsigned)a.w, (unsigned)a.h, (unsigned)(millis() - t0),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (a.err) { f.close(); displayError(a.err, true); return false; }
    int W = tftWidth, H = tftHeight + TOUCH_FOOTER_HEIGHT; // change when the picture turns
    const int home = tft.getRotation() & 3;
    int rot = home;
    const uint32_t durMs = (uint32_t)(((uint64_t)a.frames * a.usPerFrame + 50000) / 1000); // 19.999 s is 0:20
    auto msOf = [&](uint32_t n) { return (uint32_t)((uint64_t)n * a.usPerFrame / 1000); };
    // two frame buffers: one is decoded while the next frame is read into the other
    uint32_t bufCap = 0;
    for (uint32_t i = 0; i < a.frames; ++i) bufCap = max(bufCap, a.len[i]);
    bufCap = (bufCap + 1024 + 511) & ~511u; // whole sectors are read, see Src
    uint8_t *bufs[2] = {(uint8_t *)heap_caps_malloc(bufCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                        (uint8_t *)heap_caps_malloc(bufCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)};
    if (!bufs[0] || !bufs[1]) {
        for (auto *b : bufs) if (b) psFree(b);
        aviFree(a); f.close(); displayError("Speicher knapp", true); return false;
    }
    f.close();
    rot = ultraTiltOpen(home, home == 1);
    if (rot != home) { ultraRotate(rot); W = tftWidth; H = tftHeight + TOUCH_FOOTER_HEIGHT; }
    src.open(path);
    srcSound.open(path);
    bool fastOk = fastStart(a, W, H, rot);
    fast.a = &a; // readFrame() works without direct output too
    uint8_t *veilMem = fastOk ? (uint8_t *)heap_caps_malloc(UltraVeil::bytes(min(W, H), max(W, H)), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (fastOk && !veilMem) { fastStop(); fastOk = false; }
    UltraVeil::attach(veilMem, min(W, H), max(W, H), (rot + 1) & 3);
    static bool soundSet = false; // first video since boot: take over the sound settings of the watch
    if (!soundSet) { soundSet = true; UltraVSound::a.volume = constrain(bruceConfig.soundVolume, 0, 100); UltraVSound::a.mute = !bruceConfig.soundEnabled; }
    bool sound = UltraVSound::open(a);
    if (!sound && a.ch && a.chunks && dec[1].jd) { // sound first, second core only if there is room for both
        dec[1].jd->~JPEGDEC(); heap_caps_free(dec[1].jd); dec[1].jd = nullptr;
        sound = UltraVSound::open(a);
    }
    Serial.printf("[Video] direct=%s cores=%d sound=%s %u Hz sd=%u Hz heap=%u largest=%u\n", fastOk ? "yes" : "no (canvas)",
                  fastOk && dec[1].jd ? 2 : 1, sound ? "yes" : a.ch ? "failed" : "none", (unsigned)a.rate, (unsigned)ultraSdHz,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    UltraPics::Image img{};
    Frames fr;
    Still still;
    ultraTiltLoad();
    uint32_t turns = 0;
    inputLock();
    const bool swipe = ultraSwipeEnabled, zones = touchZoneOutsideFooterEnabled;
    inputUnlock();
    uint32_t seen = 0;
    viewerInput(seen);
    const std::vector<Option> snap = {{"Schliessen", []() {}}};
    ultraPublish(snap, "Video", 0);
    // finger: raw points, so the bar follows while dragging and the picture seeks live
    int fn = 0, fx0 = 0, fy0 = 0, fx = 0, fy = 0, vol0 = 0;
    uint32_t grabAt = 0;
    enum { Idle, Tap, Bar, Swipe, Volume } hand = Idle;
    bool resume = false;            // was playing before the finger seeks
    uint32_t seeks = 0;
    const uint32_t span = min<uint32_t>(a.frames - 1, max<uint32_t>(1, (uint32_t)(60000ULL * 1000 / max<uint32_t>(1, a.usPerFrame))));
    inputLock(); ultraRawMode = true; inputUnlock();
    bool paused = false, controls = true, ended = false;
    uint32_t controlsSince = millis();
    bool fresh = true;              // the 4 s start when the controls are really on the panel
    uint32_t cur = 0;               // frame to show / shown
    int64_t last = -1;              // frame on the panel
    int curB = 0;                   // buffer with the frame in work
    uint32_t pre = kNone;           // frame the helper reads into the other buffer
    uint32_t base = millis();       // time of frame 0 (follows the sound)
    bool sync = true;               // (re)start sound and clock at `cur`
    bool redraw = true;             // show the current frame again (pause/controls)
    bool direct = false;            // panel is driven directly (canvas is stale)
    bool veilAll = true;            // controls changed: draw the whole layer again
    uint32_t veilSec = kNone;       // time shown in the bar
    float work = 45;                // average time per frame, ms
    int fastBad = 0;
    // statistics: different frames per second of playing time, longest gap between two of them
    uint32_t bad = 0, good0 = 0, shown = 0, straight = 0, skipped = 0, workSum = 0, resyncs = 0;
    uint32_t playMs = 0, lastShowAt = 0, gapMax = 0, ctlShown = 0, ctlMs = 0;
    const char *why = "stop";
    // go on where the film was left
    UltraResume::List places;
    const uint32_t film = UltraResume::idOf(a, durMs);
    if (film) resumeLoad(places);
    uint32_t held = film ? places.find(film) : 0; // remembered place
    uint32_t savedAt = millis();
    bool moved = false;             // sought since the last save: the place may also go back
    const uint32_t from = UltraResume::startAt(held, durMs);
    cur = min((uint32_t)((uint64_t)from * 1000 / a.usPerFrame), a.frames - 1);
    last = (int64_t)cur - 1;
    offer = cur > 0;
    if (film) Serial.printf("[Video] film %08x: remembered %u ms, start at frame %u (%d films)\n", (unsigned)film, (unsigned)held, (unsigned)cur, places.n);
    auto remember = [&](const char *when) {
        savedAt = millis();
        if (!film) return;
        const uint32_t ms = UltraResume::keep(ended ? durMs : msOf(cur), durMs);
        if (ms == UltraResume::kSkip || (ms && ms <= held && !moved)) return; // the few seconds repeated at the start
        moved = false;
        held = ms;
        if (!places.put(film, ms)) return;
        const int64_t t = esp_timer_get_time();
        const bool ok = resumeSave(places);
        Serial.printf("[Video] place %u ms (%s) %s, %u us\n", (unsigned)ms, when, ok ? "saved" : "NOT saved", (unsigned)(esp_timer_get_time() - t));
    };
    tft.fillScreen(TFT_BLACK);
    while (!ultraStopping()) {
        if (ultraShowAlarm() || ultraMenuRest()) { // drew on the canvas
            tft.fillScreen(TFT_BLACK);
            redraw = sync = true; direct = false; lastShowAt = 0;
        }
        if (isSleeping || isScreenOff) { // screen off: pause, show the controls on return
            if (!paused) { paused = controls = veilAll = true; UltraVSound::play(false); Serial.println("[Video] pause (screen off)"); remember("screen off"); }
            redraw = true;
            delay(25);
            continue;
        }
        if (!paused) previousMillis = millis(); // no dimming while a video plays
        const int side = hand == Idle && !fn ? ultraTiltSide(rot, home == 1) : rot; // never under a finger
        if (side != rot) {
            const uint32_t t0 = millis();
            waitJob();
            if (direct) { fastDrain(); direct = false; }
            canvasPanelChanged();
            ultraRotate(side); // screen, menus and touch; not stored
            rot = side;
            W = tftWidth; H = tftHeight + TOUCH_FOOTER_HEIGHT;
            if (fastOk) fastFit(W, H, rot);
            UltraVeil::attach(veilMem, min(W, H), max(W, H), (rot + 1) & 3);
            veilAll = redraw = true;
            ++turns;
            Serial.printf("[Video] turned to %d, %dx%d, picture %dx%d, %u ms\n", rot, W, H, fast.fit.w, fast.fit.h, (unsigned)(millis() - t0));
        }
        if (!paused && millis() - savedAt >= UltraResume::kEvery) remember("minute");
        if (offer && (ended || msOf(cur) > from + UltraResume::kOffer)) { offer = false; veilAll = true; }
        if (!paused && !ended) {
            if (sync) {
                sync = false;
                waitJob();
                UltraVSound::seek(a, msOf(cur));
                UltraVSound::fill(srcSound, a, 24576);
                UltraVSound::play(true);
                base = millis() - msOf(cur);
                lastShowAt = 0;
            }
            uint32_t ms;
            if (UltraVSound::clock(a, ms)) {
                const int err = (int)(millis() - base) - (int)ms;
                if (abs(err) > 30) { base = millis() - ms; resyncs++; }
            }
            const uint32_t due = (uint32_t)((uint64_t)(millis() - base) * 1000 / a.usPerFrame);
            if (due >= a.frames) {
                ended = paused = controls = veilAll = redraw = true;
                cur = a.frames - 1;
                UltraVSound::play(false);
                remember("end");
            } else if ((int64_t)due > last || redraw) {
                uint32_t n = max<uint32_t>(due, cur);
                // the frame read ahead is at most two frames old: showing it beats reading another one
                if (pre != kNone && (int64_t)pre > last && pre < n && n - pre <= 2) n = pre;
                cur = n;
                redraw = true;
            }
        }
        if (redraw) {
            redraw = false;
            const uint32_t t0 = millis();
            waitJob();
            if (pre == cur && fast.readOk) curB ^= 1;
            else if (!readFrame(cur, bufs[curB])) { why = "read"; displayError("SD Lesefehler", true); break; }
            pre = kNone;
            const uint32_t n = a.len[cur];
            uint8_t *buf = bufs[curB] + Src::lead(a.off[cur]);
            bool good = false, isDirect = false;
            // direct while playing and while a finger seeks; a still picture goes to the canvas
            if (fastOk && !ended && (!paused || hand != Idle)) {
                if (!direct) { // from the canvas: finish its flush, then everything around the picture
                    tft.display();
                    canvasPanelChanged();
                    direct = veilAll = true;
                }
                const uint32_t sec = paused ? msOf(cur) : msOf(cur) / 1000;
                if (veilAll) {
                    veilAll = false;
                    if (controls) { UltraOv::begin(W, H); veilDraw(W, H, paused, msOf(cur), durMs, false); }
                    else UltraVeil::v.on = false;
                    border(0, H);
                } else if (controls && sec != veilSec) {
                    veilDraw(W, H, paused, msOf(cur), durMs, true);
                    border(H - kBarTop, H - kBarEnd);
                }
                veilSec = sec;
                // read ahead what will be due when this frame is done
                uint32_t want = kNone;
                if (!paused && cur + 1 < a.frames) {
                    want = (uint32_t)((uint64_t)(millis() + (uint32_t)work - base) * 1000 / a.usPerFrame);
                    want = min(max(want, cur + 1), min(cur + 5, a.frames - 1));
                }
                isDirect = good = fastFrame(buf, n, want, bufs[curB ^ 1], paused ? 0 : 6144);
                if (fast.jobOut) pre = want;
                if (!good && ++fastBad >= 3) { fastOk = false; Serial.println("[Video] direct output off"); }
            }
            if (!good) {
                waitJob();
                if (direct) { fastDrain(); direct = false; }
                good = decodeFrame(fr, buf, n, img);
                if (good) img = fitted(still, img, W, H);
                if (!fastOk && !paused) UltraVSound::fill(srcSound, a, 16384);
            }
            if (!good && !bad++) Serial.printf("[Video] frame %u: %s\n", (unsigned)cur, fr.err ? fr.err : "-");
            if (!good && !good0 && bad >= 3) { // nothing decodable at the start: say so instead of black
                why = "format";
                Serial.printf("[Video] unsupported frames: %s\n", fr.err ? fr.err : "-");
                displayError("Video beschädigt oder kein MJPEG. Am PC neu umwandeln", true);
                break;
            }
            good0 += good;
            if (good && !isDirect) {
                if (!controls) { GuitionCanvasGuard frame; tft.fillScreen(TFT_BLACK); push(img, W, H); }
                else drawControls(img, W, H, paused, msOf(cur), durMs);
            }
            const uint32_t t1 = millis();
            if (good && !paused) {
                work = work * 0.8f + (t1 - t0) * 0.2f;
                if ((int64_t)cur > last) {
                    if (last >= 0) skipped += (uint32_t)(cur - last - 1);
                    if (lastShowAt) {
                        const uint32_t g = t1 - lastShowAt;
                        playMs += g; gapMax = max(gapMax, g); shown++; workSum += t1 - t0;
                        if (controls) { ctlMs += g; ctlShown++; }
                    }
                    if (isDirect) straight++;
                }
                lastShowAt = t1;
            }
            last = cur; // also a broken frame: keep the old picture, go on with the next one
            if (fresh && controls) { fresh = false; controlsSince = millis(); }
        }
        if (controls && !fresh && !paused && hand == Idle && millis() - controlsSince >= kHintMs) {
            controls = false;
            veilAll = redraw = true;
        }
        // input: keys and USB as in the viewer, fingers raw
        bool close = false;
        int jump = 0;
        inputLock();
        if (EscPress) close = true, why = "esc";
        else if (forceMenuOption == 0) close = true, why = "usb";
        if (NextPagePress || NextPress) jump = 1;
        else if (PrevPagePress || PrevPress) jump = -1;
        const bool any = close || jump || SelPress;
        bool toggle = SelPress;
        if (any) {
            touchPoint.Clear();
            EscPress = false; SelPress = false; NextPagePress = false; PrevPagePress = false; AnyKeyPress = false;
            NextPress = false; PrevPress = false;
            forceMenuOption = -1;
        }
        inputUnlock();
        if (any) previousMillis = millis();
        if (close) break;
        const int lx = kBarX, lw = W - 2 * lx;
        auto seekTo = [&](int64_t frame) {
            const uint32_t to = (uint32_t)max<int64_t>(0, min<int64_t>(frame, a.frames - 1));
            if (ended) { ended = false; redraw = true; }
            if (to != cur) { cur = to; redraw = true; ++seeks; }
            last = (int64_t)cur - 1;
            sync = moved = true;
            if (offer) { offer = false; veilAll = true; }
        };
        auto barTo = [&](int x) { seekTo((int64_t)constrain(x - lx, 0, lw) * (a.frames - 1) / max(1, lw)); };
        auto hold = [&]() { resume = !paused || ended; paused = controls = redraw = veilAll = true; UltraVSound::play(false); };
        UltraRawEvent ev;
        while (!close && !jump && !toggle && ultraRawPop(ev)) { // taps are never lost, however long a frame takes
            const int nn = ev.n, rx = ev.x[0], ry = ev.y[0];
            if (nn && !fn) {
                fx0 = fx = rx; fy0 = fy = ry; hand = Tap;
                if (controls && durMs && nn == 1 && barZone(W, H).hit(rx, ry)) { hand = Bar; hold(); barTo(rx); ultraHapticTick(); }
            } else if (nn) {
                fx = rx; fy = ry;
                if (hand == Tap && abs(rx - fx0) >= 24 && abs(rx - fx0) > abs(ry - fy0)) { hand = Swipe; hold(); grabAt = cur; fx0 = rx; }
                else if (hand == Tap && sound && abs(ry - fy0) >= 24 && abs(ry - fy0) > abs(rx - fx0)) {
                    hand = Volume; fy0 = ry; vol0 = UltraVSound::a.mute ? 0 : UltraVSound::a.volume;
                    controls = redraw = veilAll = true;
                }
                if (hand == Bar) barTo(rx);
                else if (hand == Swipe) seekTo((int64_t)grabAt + (int64_t)(rx - fx0) * span / W);
                else if (hand == Volume) { // half the height = 100 %, steps of 5 %
                    const int v = constrain((vol0 + (fy0 - ry) * 200 / H + 2) / 5 * 5, 0, UltraLoud::kMax);
                    if (v != UltraVSound::a.volume || UltraVSound::a.mute) { UltraVSound::a.volume = v; UltraVSound::a.mute = false; redraw = veilAll = true; }
                }
            } else if (fn) {
                if (hand == Bar || hand == Swipe) {
                    Serial.printf("[Video] seek %u by %s, %u steps\n", (unsigned)cur, hand == Bar ? "bar" : "swipe", (unsigned)seeks);
                    seeks = 0;
                    if (resume && cur + 1 < a.frames) paused = false;
                    redraw = veilAll = sync = true;
                } else if (hand == Volume) {
                    Serial.printf("[Video] volume %d\n", (int)UltraVSound::a.volume);
                } else if (hand == Tap && abs(fx - fx0) < 24 && abs(fy - fy0) < 24) {
                    ultraHapticTick();
                    const int cx = W / 2, cy = H / 2;
                    if (!controls) { controls = redraw = veilAll = true; Serial.println("[Video] controls"); }
                    else if (UltraOv::closeHit(fx0, fy0)) { why = "x"; close = true; break; }
                    else if (sound && soundBox().hit(fx0, fy0, 6)) {
                        UltraVSound::a.mute = !UltraVSound::a.mute;
                        if (!UltraVSound::a.mute && !UltraVSound::a.volume) UltraVSound::a.volume = 40;
                        redraw = veilAll = true;
                        Serial.printf("[Video] sound %s\n", UltraVSound::a.mute ? "off" : "on");
                    }
                    else if (offer && offerBox(W, H).hit(fx0, fy0, 6)) {
                        UltraVSound::play(false);
                        seekTo(0);
                        paused = false;
                        redraw = veilAll = true;
                        Serial.println("[Video] from the start");
                    }
                    else if (UltraOv::Box{cx - 40, cy - 40, 80, 80}.hit(fx0, fy0, 4)) toggle = true;
                    else if (UltraOv::Box{cx - kSide - 32, cy - 32, 64, 64}.hit(fx0, fy0, 4)) jump = -1;
                    else if (UltraOv::Box{cx + kSide - 32, cy - 32, 64, 64}.hit(fx0, fy0, 4)) jump = 1;
                    else { controls = false; redraw = veilAll = true; Serial.println("[Video] controls off"); } // beside the buttons
                }
                hand = Idle;
                fresh = true;
            }
            fn = nn;
        }
        if (close) break;
        if (jump) {
            UltraVSound::play(false);
            seekTo((int64_t)cur + jump * (int64_t)((uint64_t)kJumpMs * 1000 / max<uint32_t>(1, a.usPerFrame)));
            controls = redraw = fresh = veilAll = true;
            Serial.printf("[Video] jump %+d -> %u\n", jump, (unsigned)cur);
        }
        if (toggle) {
            if (ended) { cur = 0; last = -1; ended = false; paused = false; }
            else paused = !paused;
            if (paused) { UltraVSound::play(false); remember("pause"); }
            controls = redraw = fresh = veilAll = sync = true;
            Serial.printf("[Video] %s\n", paused ? "pause" : "play");
        }
        delay(paused && !fn ? 15 : 1);
    }
    inputLock(); ultraRawMode = false; inputUnlock();
    waitJob();
    UltraVSound::play(false);
    if (direct) fastDrain();
    remember("close");
    offer = false;
    const uint32_t d0 = dec[0].us, d1 = dec[1].us, w0 = dec[0].waitUs, w1 = dec[1].waitUs;
    dec[0].us = dec[1].us = dec[0].waitUs = dec[1].waitUs = 0;
    const uint32_t two = fast.two, one = fast.one, row = fast.row, reads = fast.reads, readUs = fast.readUs, sendErr = fast.sendErr;
    fastStop();
    const uint32_t gaps = UltraVSound::a.gaps;
    UltraVSound::close();
    canvasPanelChanged();
    auto rate10 = [](uint32_t n, uint32_t ms) { return (unsigned)(ms ? (uint64_t)n * 10000 / ms : 0); };
    const unsigned r1 = rate10(shown, playMs), r2 = rate10(ctlShown, ctlMs), r3 = rate10(shown - ctlShown, playMs - ctlMs);
    Serial.printf("[Video] close %s shown=%u direct=%u skipped=%u bad=%u fps=%u.%u (controls %u.%u, without %u.%u) gap max=%u ms\n", why,
                  (unsigned)shown, (unsigned)straight, (unsigned)skipped, (unsigned)bad, r1 / 10, r1 % 10, r2 / 10, r2 % 10, r3 / 10, r3 % 10, (unsigned)gapMax);
    Serial.printf("[Video] frame avg=%u ms, two cores=%u one=%u cut=%u, read avg=%u us, sound gaps=%u resync=%u, send errors=%u, play=%u ms\n",
                  (unsigned)(shown ? workSum / shown : 0), (unsigned)two, (unsigned)one, (unsigned)row, (unsigned)(reads ? readUs / reads : 0),
                  (unsigned)gaps, (unsigned)resyncs, (unsigned)sendErr, (unsigned)playMs);
    Serial.printf("[Video] decode core1=%u us (waiting %u) core0=%u us (waiting %u) min heap=%u\n", (unsigned)(d0 / max<uint32_t>(1, one + two)),
                  (unsigned)(w0 / max<uint32_t>(1, one + two)), (unsigned)(d1 / max<uint32_t>(1, two)), (unsigned)(w1 / max<uint32_t>(1, two)),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    ultraTiltClose();
    if (turns) Serial.printf("[Video] turned %u times\n", (unsigned)turns);
    if (still.px) psFree(still.px);
    if (fr.px) psFree(fr.px);
    if (fr.work) heap_caps_free(fr.work);
    img.px = nullptr;
    for (auto *b : bufs) psFree(b);
    UltraVeil::attach(nullptr, 0, 0);
    if (veilMem) psFree(veilMem);
    jdFree();
    aviFree(a);
    UltraOv::end();
    src.close();
    srcSound.close();
    if (rot != home) ultraRotate(home); // the menus stay as they were set
    ultraHideMenu();
    inputLock();
    ultraSwipeEnabled = swipe;
    touchZoneOutsideFooterEnabled = zones;
    touchPoint.Clear();
    EscPress = false; NextPagePress = false; PrevPagePress = false; NextPress = false; PrevPress = false;
    inputUnlock();
    return true;
}
