// Bluetooth transport for the MeshCore phone apps, see ultra_mc_phone.h.
// Ausfall: too little memory -> state NoMemory, tried again every 10 s, MeshCore itself goes on. Another Bluetooth
// tool -> link off, back 5 s after the stack is free. Phone gone -> advertising again.
#if __has_include(<ultra_ui.h>) && !defined(LITE_VERSION)
#include "ultra_mc_phone.h"
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <atomic>
#include <esp_bt.h>
#include <esp_heap_caps.h>

namespace UltraPhone {
static constexpr const char *kService = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E", *kRx = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E",
                            *kTx = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";
// The stack needs 64-71 KB with the host in internal RAM (measured 29.12.2026), less with the host in PSRAM.
static constexpr size_t kNeedFree = 75 * 1024, kNeedBlock = 8 * 1024;   // after Wi-Fi: 93 KB free, largest block 14 KB

struct Frame { uint8_t len, buf[kFrame]; };
template <unsigned N> struct Ring {        // one writer, one reader
    Frame *f = nullptr;
    std::atomic<uint32_t> in{0}, out{0};
    bool ready() { return f || (f = static_cast<Frame *>(heap_caps_malloc(N * sizeof(Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))); }
    size_t used() const { return in - out; }
    bool put(const uint8_t *d, size_t n) {
        if (!f || !n || n > kFrame || used() >= N) return false;
        Frame &x = f[in % N];
        x.len = n;
        memcpy(x.buf, d, n);
        ++in;
        return true;
    }
    Frame *front() { return used() ? &f[out % N] : nullptr; }
    void clear() { out = in.load(); }
};
static constexpr unsigned kQueue = 32;
static Ring<kQueue> rx, tx;                // rx: written by the Bluetooth task; tx: written and read by the MeshCore task

static std::atomic<State> now{Off};
static std::atomic<int> holds{0};
static std::atomic<bool> up{false}, asked{false}, secure{false}, listening{false}, dropped{false};
static std::atomic<uint32_t> retryAt{0};
static std::atomic<uint16_t> handle{BLE_HS_CONN_HANDLE_NONE};
static uint32_t pinCode = 0;
static NimBLECharacteristic *txChar = nullptr;

struct ServerEvents : NimBLEServerCallbacks {
    void onConnect(NimBLEServer *, NimBLEConnInfo &c) override {
        handle = c.getConnHandle();
        now = Pairing;
        Serial.println("[Handy] verbunden, wartet auf Kopplung");
    }
    void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int reason) override {
        secure = listening = false;
        handle = BLE_HS_CONN_HANDLE_NONE;
        dropped = true;
        now = Ready;
        Serial.printf("[Handy] getrennt, Grund %d\n", reason);
    }
    uint32_t onPassKeyDisplay() override { return pinCode; }
    void onAuthenticationComplete(NimBLEConnInfo &c) override {
        const bool ok = c.isEncrypted() && c.isAuthenticated();
        secure = ok;
        if (ok) now = Connected;
        Serial.printf("[Handy] Kopplung %s\n", ok ? "ok" : "abgelehnt");
        if (!ok) NimBLEDevice::getServer()->disconnect(c.getConnHandle());
    }
};
struct CharEvents : NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *ch, NimBLEConnInfo &) override {
        if (!secure) return;
        const NimBLEAttValue v = ch->getValue();
        if (!rx.put(v.data(), v.size())) Serial.printf("[Handy] Rahmen verworfen, %u B\n", (unsigned)v.size());
    }
    void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &, uint16_t v) override { listening = v & 1; }
};
static ServerEvents serverEvents;
static CharEvents charEvents;

static bool open(const char *name) {
    if (!rx.ready() || !tx.ready()) return false;
    const String full = String("MeshCore-") + name;
    if (!NimBLEDevice::init(full.c_str())) return false;
    NimBLEDevice::setMTU(247);
    NimBLEDevice::setSecurityAuth(true, true, true);          // bonding, PIN, secure connections
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
    NimBLEDevice::setSecurityPasskey(pinCode);
    NimBLEServer *server = NimBLEDevice::createServer();
    server->setCallbacks(&serverEvents, false);
    server->advertiseOnDisconnect(true);
    NimBLEService *service = server->createService(kService);
    txChar = service->createCharacteristic(kTx, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN, kFrame);
    NimBLECharacteristic *in = service->createCharacteristic(kRx, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN, kFrame);
    txChar->setCallbacks(&charEvents);
    in->setCallbacks(&charEvents);
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    adv->enableScanResponse(true);                            // the name does not fit beside the 128-bit service
    adv->addServiceUUID(kService);
    NimBLEAdvertisementData answer;
    answer.setName(std::string(full.c_str()).substr(0, 29));
    adv->setScanResponseData(answer);
    adv->setMinInterval(244);                                 // 152.5 ms: quickest of Apple's economical steps
    adv->setMaxInterval(338);
    server->start();
    return adv->start();
}
static void shut() {
    // Only our own stack: after yield() nobody else can have started one before `up` is false.
    if (NimBLEDevice::isInitialized()) NimBLEDevice::deinit(true);
    else {                                                    // a start that failed half way
        if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) esp_bt_controller_disable();
        if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE) esp_bt_controller_deinit();
    }
    txChar = nullptr;
    secure = listening = false;
    handle = BLE_HS_CONN_HANDLE_NONE;
    rx.clear(); tx.clear();
    now = Off;
    up = false;
    Serial.printf("[Handy] Bluetooth aus, intern frei=%u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void service(bool want, const char *name, uint32_t pin) {
    // Wi-Fi and this link together leave 2-8 KB of internal RAM (measured 29.12.2026): Wi-Fi goes first.
    const bool wifi = WiFi.getMode() != WIFI_MODE_NULL;
    const bool pause = holds > 0 || asked || wifi;
    if (up) {
        if (!want || pause) { shut(); asked = false; retryAt = millis() + (want ? 5000 : 0); return; }
        if (dropped.exchange(false)) { rx.clear(); tx.clear(); }
        if (secure && listening) {
            static uint32_t last = 0;
            Frame *f = tx.front();
            if (f && millis() - last >= 15 && txChar->notify(f->buf, f->len, handle)) { ++tx.out; last = millis(); }
        }
        return;
    }
    asked = false;
    if (!want) { now = Off; return; }
    if (wifi) { now = Wifi; retryAt = millis() + 3000; return; }
    if (now == Wifi) now = Off;
    if (pause || int32_t(millis() - retryAt) < 0) return;
    if (NimBLEDevice::isInitialized()) { retryAt = millis() + 5000; now = Off; return; }   // a Bluetooth tool is running
    const size_t free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), block = heap_caps_get_largest_free_block(MALLOC_CAP_DMA);
    if (free < kNeedFree || block < kNeedBlock) {
        if (now != NoMemory) Serial.printf("[Handy] zu wenig Speicher: frei=%u Block=%u\n", (unsigned)free, (unsigned)block);
        now = NoMemory;
        retryAt = millis() + 10000;
        return;
    }
    pinCode = pin;
    up = true;                                                // from here on yield() waits for shut()
    if (!open(name)) { shut(); now = NoMemory; retryAt = millis() + 10000; Serial.println("[Handy] Bluetooth startet nicht"); return; }
    now = Ready;
    Serial.printf("[Handy] sichtbar als MeshCore-%s, intern frei=%u (vorher %u) Block=%u\n", name, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)free, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
}
size_t receive(uint8_t *out) {
    Frame *f = rx.front();
    if (!f) return 0;
    const size_t n = f->len;
    memcpy(out, f->buf, n);
    ++rx.out;
    return n;
}
bool send(const uint8_t *data, size_t len) { return secure && tx.put(data, len); }
size_t room() { return kQueue - tx.used(); }
void restart() { if (up) { shut(); retryAt = millis() + 300; } }
State state() { return now; }
bool connected() { return secure; }
void yield() {
    retryAt = millis() + 5000;
    asked = true;                                             // also if it is just about to start
    for (const uint32_t t = millis(); up && millis() - t < 4000;) delay(5);
}
Hold::Hold() { ++holds; yield(); }
Hold::~Hold() { retryAt = millis() + 3000; --holds; }
} // namespace UltraPhone
#endif
