// MeshCore chat client on the SX1262 of the T-Watch Ultra (29.12.2026). Protocol: lib/MeshCore (MIT).
// Swiss community settings: 869.618 MHz, 62.5 kHz, SF8, CR 4/8 (meshcore.ch).
// One task owns the protocol and the radio; the screens only copy data out under the lock.
// Ausfall: radio does not start -> reason for the screen; no PSRAM -> reason; LittleFS full -> messages stay
// in RAM until the module closes; a broken file is ignored and written again.
#if __has_include(<ultra_ui.h>) && !defined(LITE_VERSION)
#include "core/ultra_mesh_limits.h"
#include "ultra_meshcore.h"
#include "ultra_mc_chats.h"
#include "ultra_mc_phone.h"
#include "ultra_mc_relays.h"
#include <LittleFS.h>
#include <RadioLib.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <globals.h>
#include <Preferences.h>
#include <atomic>
#include <mbedtls/md.h>
#include <helpers/BaseChatMesh.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <algorithm>
#include <functional>
#include <new>

SX1262 *ultraMeshRadioOpen(bool quiet);   // LoRaMesh.inc, quiet = no message on the screen
void ultraMeshRadioClose();
extern void ultraHapticTick();
extern uint16_t ultraBatteryMillivolt();   // board interface.cpp

namespace UltraMC {
static SemaphoreHandle_t mutex() {
    static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
    return m;
}
struct Lock {
    Lock() { xSemaphoreTakeRecursive(mutex(), portMAX_DELAY); }
    ~Lock() { xSemaphoreGiveRecursive(mutex()); }
};
static volatile uint32_t rev = 1, packetRev = 1;
static int32_t fixLat = 0, fixLon = 0;       // last GPS fix, stored with the heard devices
static uint32_t fixTime = 0;
static volatile bool screenOpen = false;     // the MeshCore screens are in front
static std::atomic<unsigned> news{0};        // unread in all chats, see recount()
static uint32_t counted = 0;                 // the rev it was counted at
static uint32_t localNow() { return (uint32_t)time(nullptr); }
static uint32_t utcNow() { return localNow() - (int32_t)((bruceConfig.tmz + (bruceConfig.dst ? 1 : 0)) * 3600); }

// ---- phone link: stored switch and PIN ----
static volatile bool phoneOn = false;
static uint32_t phonePin() {
    static uint32_t pin = 0;
    Preferences p;
    if (!pin && p.begin("ultra-ui", false)) {
        pin = p.getUInt("meshPin", 0);
        if (pin < 100000 || pin > 999999) { pin = 100000 + esp_random() % 900000; p.putUInt("meshPin", pin); }
        p.end();
    }
    return pin;
}
static bool phoneWanted() { return phoneOn; }

struct Millis : mesh::MillisecondClock { unsigned long getMillis() override { return millis(); } };
struct Clock : mesh::RTCClock {
    uint32_t getCurrentTime() override { return utcNow(); }
    void setCurrentTime(uint32_t) override {}   // the watch keeps its own time
};
struct Rng : mesh::RNG { void random(uint8_t *d, size_t n) override { esp_fill_random(d, n); } };

// ---- radio ----
static volatile bool irq = false;
static void IRAM_ATTR onIrq() { irq = true; }
class Sx : public mesh::Radio {
    SX1262 *r;                   // nullptr while another tool has the chip
    enum { Idle, Rx, Tx } state = Idle;
    uint32_t activity = 0;
    bool header = false;
    int floorSum = 0, floorN = 0, floorDb = 0;
    struct SimIn { int n; float rssi, snr; uint8_t b[256]; };
    static constexpr uint8_t kSim = 8;
    SimIn *simIn = nullptr;      // set = simulation: the chip stays in standby, the PC is the air
    uint8_t simHead = 0, simCount = 0;
    uint32_t simEnd = 0;
public:
    uint32_t nSim = 0;
    ~Sx() { heap_caps_free(simIn); }
    bool sim() const { return simIn; }
    bool simStart() {            // only while nothing is on its way out
        if (simIn || state == Tx) return simIn;
        SimIn *p = static_cast<SimIn *>(heap_caps_malloc(kSim * sizeof(SimIn), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!p) return false;
        if (r) r->standby();
        simIn = p; state = Idle; irq = false; floorDb = -112;
        return true;
    }
    bool simPut(const uint8_t *b, int n, float snrDb, float dbm) {
        if (!simIn || simCount >= kSim || n < 1 || n > 255) return false;
        SimIn &p = simIn[(simHead + simCount++) % kSim];
        p.n = n; p.rssi = dbm; p.snr = snrDb;
        memcpy(p.b, b, n);
        return true;
    }
    uint32_t nRx = 0, nBad = 0, nTx = 0, nFail = 0;
    float rssi = 0, snr = 0;
    explicit Sx(SX1262 &radio) : r(&radio) {}
    void attach(SX1262 *radio) { r = radio; state = Idle; if (r) begin(); }
    bool sending() const { return state == Tx; }
    bool listening() const { return r && !simIn && state == Rx && !irq; }
    bool power(int dbm) {
        if (!r || simIn) return true;             // set again when the chip is back
        if (state == Tx) return false;
        r->standby();
        const int rc = r->setOutputPower(dbm);
        Serial.printf("[MeshCore] Sendeleistung %d dBm rc=%d\n", dbm, rc);
        listen();
        return true;
    }
    void begin() override { irq = false; r->setDio1Action(onIrq); listen(); }
    void listen() {
        irq = false;
        if (simIn) { state = Rx; return; }
        const int rc = r->startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF,
                                      RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
                                      RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
        activity = 0; header = false;
        state = rc == RADIOLIB_ERR_NONE ? Rx : Idle;
        if (rc) Serial.printf("[MeshCore] startReceive rc=%d\n", rc);
    }
    bool probeArm(uint32_t ms) {  // L1: the end of this receive time raises DIO1, like a packet does
        if (!r || simIn || state != Rx || irq) return false;
        r->standby();
        return r->startReceive(ms * 64, RADIOLIB_IRQ_RX_DEFAULT_FLAGS, RADIOLIB_IRQ_RX_DEFAULT_MASK | (1UL << RADIOLIB_IRQ_TIMEOUT), 0) == RADIOLIB_ERR_NONE;
    }
    int recvRaw(uint8_t *b, int size) override {
        if (state == Tx) return 0;
        int n = 0;
        if (simIn) {
            state = Rx;
            if (!simCount) return 0;
            const SimIn &p = simIn[simHead];
            n = min<int>(p.n, size);
            memcpy(b, p.b, n);
            rssi = p.rssi; snr = p.snr; ++nRx;
            simHead = (simHead + 1) % kSim; --simCount;
            return n;
        }
        if (state == Rx && irq) {
            irq = false;
            n = min<int>(r->getPacketLength(), size);
            bool crc = true;
            const int rc = n > 0 ? r->readData(b, n) : -1;
            if (!rc) r->getLoRaRxHeaderInfo(nullptr, &crc);
            rssi = r->getRSSI(); snr = r->getSNR();
            if (rc || !crc) { ++nBad; n = 0; } else ++nRx;
            state = Idle;
        }
        if (state == Idle) listen();
        return n;
    }
    uint32_t getEstAirtimeFor(int n) override {   // SF8, 62.5 kHz, CR 4/8, preamble 32: also right without a chip
        return uint32_t((32 + 4.25f + 8 + (8 * n + 12 + 31) / 32 * 8) * 4.096f);
    }
    float packetScore(float s, int n) override { return constrain((s + 10.f) / 10.f * (1.f - n / 256.f), 0.f, 1.f); }
    bool startSendRaw(const uint8_t *b, int n) override {
        if (simIn) {             // never reaches the chip
            static char hex[2 * 255 + 1];
            for (int i = 0; i < n && i < 255; ++i) snprintf(hex + 2 * i, 3, "%02x", b[i]);
            Serial.printf("[SimTX] %d %s\n", n, hex);
            simEnd = millis() + getEstAirtimeFor(n); state = Tx; ++nSim;
            return true;
        }
        r->standby();
        irq = false;
        const int rc = r->startTransmit(const_cast<uint8_t *>(b), n);
        Serial.printf("[MeshCore] TX %d B, %lu ms, rc=%d\n", n, (unsigned long)getEstAirtimeFor(n), rc);
        if (rc) { ++nFail; state = Idle; return false; }
        state = Tx;
        return true;
    }
    bool isSendComplete() override {
        if (simIn) return state == Tx && int32_t(millis() - simEnd) >= 0;
        if (state != Tx || !irq) return false;
        irq = false; ++nTx;
        return true;
    }
    void onSendFinished() override { if (r && !simIn) r->finishTransmit(); state = Idle; irq = false; }
    bool isInRecvMode() const override { return state == Rx; }
    // same idea as MeshCore's CustomSX1262: preamble or header seen = a packet is coming in, with timeouts
    bool isReceiving() override {
        if (state != Rx || simIn) return false;
        const uint32_t f = r->getIrqFlags(), now = millis();
        if (f & RADIOLIB_SX126X_IRQ_HEADER_VALID) {
            if (!header) { header = true; activity = now; }
            if (now - activity < 4000) return true;
        } else if (f & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED) {
            if (!activity) activity = now ? now : 1;
            if (now - activity < 200) return true;
        } else { activity = 0; header = false; return false; }
        r->clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_HEADER_ERR);
        activity = 0; header = false;
        return false;
    }
    int getNoiseFloor() const override { return floorDb; }
    void triggerNoiseFloorCalibrate(int) override { floorSum = floorN = 0; }
    void loop() override {
        if (state != Rx || simIn || floorN >= 64) return;
        floorSum += (int)r->getRSSI(false);
        if (++floorN == 64) floorDb = floorSum / 64;
    }
    float getLastRSSI() const override { return rssi; }
    float getLastSNR() const override { return snr; }
};

// ---- node ----
constexpr const char *kDir = "/mesh", *kId = "/mesh/id.bin", *kContacts = "/mesh/kontakte2.bin", *kContacts1 = "/mesh/kontakte1.bin", *kChannels = "/mesh/kanaele1.bin",
                     *kMsgs = "/mesh/nachrichten1.bin", *kHeardFile = "/mesh/geraete1.bin", *kMarks = "/mesh/chats1.bin", *kBlocked = "/mesh/blockiert1.bin";
constexpr size_t kKeep = 400, kFile = 900, kHeard = 96, kPackets = 50, kBlockMax = 200;
constexpr const char *kPublicKey = "izOH6cXN6mrJ5e26oRXNcg==";   // public channel, the same on every MeshCore device

template <class T> struct PsAlloc {
    using value_type = T;
    PsAlloc() = default;
    template <class U> PsAlloc(const PsAlloc<U> &) {}
    T *allocate(size_t n) {
        void *p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) abort();
        return static_cast<T *>(p);
    }
    void deallocate(T *p, size_t) { heap_caps_free(p); }
    template <class U> bool operator==(const PsAlloc<U> &) const { return true; }
    template <class U> bool operator!=(const PsAlloc<U> &) const { return false; }
};
template <class T> using PsVector = std::vector<T, PsAlloc<T>>;

static void channelKey(const char *name, uint8_t out[8]) { mesh::Utils::sha256(out, 8, (const uint8_t *)name, strlen(name)); }
static void cut(char *dst, size_t room, const char *src) {   // never cuts inside a UTF-8 character
    size_t n = strnlen(src, room - 1);
    if (n == room - 1) while (n && (uint8_t(src[n]) & 0xC0) == 0x80) --n;
    memcpy(dst, src, n);
    dst[n] = 0;
}

class Node : public BaseChatMesh {
public:
    bool keep;                   // false = self test or simulation, nothing is stored
    PsVector<Msg> msgs;
    PsVector<Peer> heard;
    String name = "Liri Watch";
    uint32_t nextId = 1;
    size_t inFile = 0;           // records in the message file, more than msgs until it is written again
    const char *msgFile = kMsgs, *blockFile = kBlocked;
    PsVector<Blocked> blocks;
    Marks marks;
    uint32_t marksAt = 0;
    bool contactsDirty = false, heardDirty = false;
    Packet log[kPackets] = {};
    uint32_t logNext = 1, counts[16] = {};
    float rxRssi = 0, rxSnr = 0;

    Node(mesh::Radio &r, mesh::MillisecondClock &ms, mesh::RNG &rng, mesh::RTCClock &rtc, mesh::PacketManager &m,
         mesh::MeshTables &t, bool store) : BaseChatMesh(r, ms, rng, rtc, m, t), keep(store) {
        msgs.reserve(kKeep + 1);
        heard.reserve(kHeard);
        waiting.reserve(kWaiting + 1);
        mesh::Utils::sha256(app.scopeKey, 16, (const uint8_t *)"#ch", 3);
    }
#include "ultra_mc_app.inc"

    // ---- storage ----
    bool loadIdentity() {
        File f = LittleFS.open(kId, "r");
        const bool ok = f && self_id.readFrom(f);
        if (f) f.close();
        return ok;
    }
    bool saveIdentity() {
        File f = LittleFS.open(kId, "w");
        const bool ok = f && self_id.writeTo(f);
        if (f) f.close();
        return ok;
    }
    void loadContacts() {
        const bool v2 = LittleFS.exists(kContacts);   // v2 also has the position, the old file stays for a way back
        File f = LittleFS.open(v2 ? kContacts : kContacts1, "r");
        if (!f) return;
        for (;;) {
            ContactInfo c{};
            if (f.read(c.id.pub_key, 32) != 32 || f.read((uint8_t *)c.name, 32) != 32 || f.read(&c.type, 1) != 1 ||
                f.read(&c.flags, 1) != 1 || f.read(&c.out_path_len, 1) != 1 || f.read(c.out_path, MAX_PATH_SIZE) != MAX_PATH_SIZE ||
                f.read((uint8_t *)&c.last_advert_timestamp, 4) != 4 || f.read((uint8_t *)&c.lastmod, 4) != 4) break;
            if (v2 && (f.read((uint8_t *)&c.gps_lat, 4) != 4 || f.read((uint8_t *)&c.gps_lon, 4) != 4 || f.read((uint8_t *)&c.sync_since, 4) != 4)) break;
            c.name[31] = 0;
            c.shared_secret_valid = false;
            if (!addContact(c)) break;
        }
        f.close();
    }
    void saveContacts() {
        contactsDirty = false;
        if (!keep) return;
        File f = LittleFS.open(kContacts, "w");
        if (!f) return;
        ContactInfo c;
        for (auto it = startContactsIterator(); it.hasNext(this, c);) {
            if (c.type == ADV_TYPE_NONE) continue;
            f.write(c.id.pub_key, 32); f.write((uint8_t *)c.name, 32); f.write(&c.type, 1); f.write(&c.flags, 1);
            f.write(&c.out_path_len, 1); f.write(c.out_path, MAX_PATH_SIZE);
            f.write((uint8_t *)&c.last_advert_timestamp, 4); f.write((uint8_t *)&c.lastmod, 4);
            f.write((uint8_t *)&c.gps_lat, 4); f.write((uint8_t *)&c.gps_lon, 4); f.write((uint8_t *)&c.sync_since, 4);
        }
        f.close();
    }
    struct HeardHead { uint32_t magic; uint16_t size, count; int32_t lat, lon; uint32_t fix, sum; };
    static uint32_t sumOf(const void *d, size_t n) { uint32_t s; mesh::Utils::sha256((uint8_t *)&s, 4, (const uint8_t *)d, n); return s; }
    void loadHeard(const char *path) {           // damaged or other version: starts empty
        File f = LittleFS.open(path, "r");
        if (!f) return;
        HeardHead h;
        PsVector<Peer> in;
        bool ok = f.read((uint8_t *)&h, sizeof h) == sizeof h && h.magic == 0x3248434D && h.size == sizeof(Peer) && h.count <= kHeard;
        if (ok) {
            in.resize(h.count);
            const size_t n = h.count * sizeof(Peer);
            ok = (!n || f.read((uint8_t *)in.data(), n) == n) && sumOf(in.data(), n) == h.sum;
        }
        f.close();
        if (!ok) { Serial.println("[MeshCore] Geraeteliste unlesbar, beginnt leer"); return; }
        heard.assign(in.begin(), in.end());
        for (auto &p : heard) p.name[31] = 0;
        if (keep && !fixTime) { fixLat = h.lat; fixLon = h.lon; fixTime = h.fix; }
    }
    void saveHeard(const char *path) {           // written beside the old one, so a power cut leaves one of both
        heardDirty = false;
        const String tmp = String(path) + ".neu";
        File f = LittleFS.open(tmp, "w");
        if (!f) return;
        const size_t n = heard.size() * sizeof(Peer);
        const HeardHead h{0x3248434D, (uint16_t)sizeof(Peer), (uint16_t)heard.size(), fixLat, fixLon, fixTime, sumOf(heard.data(), n)};
        const bool ok = f.write((const uint8_t *)&h, sizeof h) == sizeof h && (!n || f.write((const uint8_t *)heard.data(), n) == n);
        f.close();
        if (!ok || !LittleFS.rename(tmp, path)) { LittleFS.remove(tmp); Serial.println("[MeshCore] Geraeteliste nicht gespeichert"); }
    }
    void note(const uint8_t *raw, int len, float rssi, float snr) {
        Packet p{};
        if (len <= 0 || !parsePacket(raw, len, p)) return;
        p.id = logNext; p.time = localNow(); p.rssi = (int16_t)rssi; p.snr = (int8_t)snr;
        log[logNext++ % kPackets] = p;
        ++counts[p.type];
        ++packetRev;
    }
    // ---- who hears the watch: DISCOVER_REQ to direct neighbours, repeaters answer with the SNR they measured ----
    PsVector<Nearby> near1;
    uint32_t seekTag = 0, seekAt = 0;
    bool seek() {
        uint8_t d[10] = {0x80, 1 << ADV_TYPE_REPEATER};
        getRNG()->random(d + 2, 4);
        memcpy(&seekTag, d + 2, 4);
        seekAt = millis();
        mesh::Packet *p = createControlData(d, sizeof d);
        if (p) sendZeroHop(p);
        ++rev;
        return p != nullptr;
    }
    void noteNearby(const mesh::Packet *p) {
        if (!seekTag || millis() - seekAt > 60000 || p->payload_len < 38 || p->payload[0] != (0x90 | ADV_TYPE_REPEATER) || memcmp(p->payload + 2, &seekTag, 4)) return;
        Nearby n{};
        memcpy(n.pub, p->payload + 6, 32);
        n.heard = localNow(); n.snrIn = p->getSNR(); n.snrOut = (int8_t)p->payload[1] / 4.f; n.rssi = (int16_t)rxRssi;
        size_t i = 0;
        while (i < near1.size() && memcmp(near1[i].pub, n.pub, 32)) ++i;
        if (i < near1.size()) near1[i] = n; else if (near1.size() < 32) near1.push_back(n);
        ++rev;
    }
    // ---- ask one repeater as a guest without password: login, status, neighbours. No answer = no second try ----
    RepeaterInfo info;
    uint32_t askTag = 0, askUntil = 0, askDue = 0;
    bool askWay = false;         // the way back was told
    // A repeater without our way answers through the whole net. So it gets the way first, the questions follow.
    void handleReturnPathRetry(const ContactInfo &c, const uint8_t *path, uint8_t len) override {
        if (!info.busy() || memcmp(c.id.pub_key, info.pub, 32)) { BaseChatMesh::handleReturnPathRetry(c, path, len); return; }
        if (askWay) return;
        askWay = true;
        mesh::Packet *p = createPathReturn(c.id, c.getSharedSecret(self_id), path, len, 0, nullptr, 0);
        if (p) sendDirect(p, c.out_path, c.out_path_len, 0);
    }
    ContactInfo *askWho() { return lookupContactByPubKey(info.pub, 32); }
    void askNext(uint8_t step, int rc, uint32_t timeout) {
        info.step = decltype(info.step)(rc == MSG_SEND_FAILED ? (step == RepeaterInfo::Login ? RepeaterInfo::Silent : RepeaterInfo::Done) : step);
        askUntil = millis() + timeout + 8000;         // the queue and slow repeaters need a while
        ++rev;
    }
    bool askStart(const uint8_t pub[32], bool direct) {
        info = RepeaterInfo();
        askDue = 0; askWay = false;
        memcpy(info.pub, pub, 32);
        ContactInfo *c = askWho();
        if (!c) {                                     // place for guests, never stored
            ContactInfo x{};
            memcpy(x.id.pub_key, pub, 32);
            x.type = ADV_TYPE_NONE; x.lastmod = utcNow(); x.out_path_len = direct ? 0 : OUT_PATH_UNKNOWN;
            if (addContact(x)) c = askWho();
        }
        if (!c) return false;
        uint32_t timeout = 0;
        const int rc = sendLogin(*c, "", timeout);
        askNext(RepeaterInfo::Login, rc, timeout);
        return rc != MSG_SEND_FAILED;
    }
    bool askAnswer(const ContactInfo &c, const uint8_t *d, size_t n) {
        if (!info.busy() || memcmp(c.id.pub_key, info.pub, 32)) return false;
        uint32_t timeout = 0;
        if (info.step == RepeaterInfo::Login) {
            if (d[4] != RESP_SERVER_LOGIN_OK && !(n >= 6 && !memcmp(d + 4, "OK", 2))) { info.step = RepeaterInfo::Silent; ++rev; return true; }
            askNext(RepeaterInfo::Status, MSG_SEND_SENT_DIRECT, 0);
            const int hops = c.out_path_len == OUT_PATH_UNKNOWN ? 0 : c.out_path_len & 63;
            askDue = millis() + 1500 + 700 * hops;    // the way back is out by then (500 ms wait + about 450 ms per hop)
            return true;
        }
        if (askDue || memcmp(d, &askTag, 4)) return false;
        d += 4; n -= 4;
        if (info.step == RepeaterInfo::Status) {
            if (n < 24) { info.step = RepeaterInfo::Silent; ++rev; return true; }
            memcpy(&info.milliVolt, d, 2); memcpy(&info.noise, d + 4, 2); memcpy(&info.received, d + 8, 4);
            memcpy(&info.sent, d + 12, 4); memcpy(&info.airSeconds, d + 16, 4); memcpy(&info.upSeconds, d + 20, 4);
            uint8_t q[11] = {0x06, 0, 14, 0, 0, 2, 4};    // 14 neighbours, strongest first, 4 bytes of the key
            getRNG()->random(q + 7, 4);
            const int rc = sendRequest(c, q, sizeof q, askTag, timeout);
            askNext(RepeaterInfo::Neighbours, rc, timeout);
            return true;
        }
        if (n >= 4) {
            uint16_t all, here;
            memcpy(&all, d, 2); memcpy(&here, d + 2, 2);
            info.neighbours = all;
            for (size_t i = 0; i < here && i < 14 && 4 + (i + 1) * 9 <= n; ++i) {
                const uint8_t *r = d + 4 + i * 9;
                Neighbour x{};
                memcpy(x.key, r, 4); memcpy(&x.ago, r + 4, 4); x.snr = (int8_t)r[8] / 4.f;
                info.list.push_back(x);
            }
        }
        info.step = RepeaterInfo::Done; ++rev;
        return true;
    }
    void askTick() {
        if (!info.busy()) return;
        if (askDue) {
            if (int32_t(millis() - askDue) < 0) return;
            askDue = 0;
            uint32_t timeout = 0;
            ContactInfo *c = askWho();
            const int rc = c ? sendRequest(*c, REQ_TYPE_GET_STATUS, askTag, timeout) : MSG_SEND_FAILED;
            askNext(RepeaterInfo::Status, rc, timeout);
            return;
        }
        if (int32_t(millis() - askUntil) < 0) return;
        info.step = info.step == RepeaterInfo::Neighbours ? RepeaterInfo::Done : RepeaterInfo::Silent;   // the status is already there
        ++rev;
    }
    // ---- relays that passed on own messages ----
    struct Carry { uint32_t id; uint8_t size, n, hash[16][3]; } carry[8] = {};
    uint8_t carryAt = 0;
    void noteCarriers(uint32_t id, const mesh::Packet *p) {
        const uint8_t size = p->getPathHashSize(), hops = p->getPathHashCount();
        if (size > 3 || hops * size > MAX_PATH_SIZE) return;
        Carry *c = nullptr;
        for (auto &x : carry) if (x.id == id) c = &x;
        if (!c) { c = &carry[carryAt]; carryAt = (carryAt + 1) & 7; *c = Carry{}; c->id = id; c->size = size; }
        if (c->size != size) return;
        for (int i = 0; i < hops && c->n < 16; ++i) {
            bool known = false;
            for (int k = 0; k < c->n; ++k) known |= !memcmp(c->hash[k], p->path + i * size, size);
            if (!known) memcpy(c->hash[c->n++], p->path + i * size, size);
        }
    }
    void loadChannels() {
        addChannel("\xC3\x96" "ffentlich", kPublicKey);
        File f = LittleFS.open(kChannels, "r");
        if (!f) return;
        for (int i = 1; i < MAX_GROUP_CHANNELS; ++i) {
            ChannelDetails d{};
            if (f.read((uint8_t *)d.name, 32) != 32 || f.read(d.channel.secret, 32) != 32) break;
            d.name[31] = 0;
            if (d.name[0]) setChannel(i, d);
        }
        f.close();
    }
    void saveChannels() {
        if (!keep) return;
        File f = LittleFS.open(kChannels, "w");
        if (!f) return;
        for (int i = 1; i < MAX_GROUP_CHANNELS; ++i) {
            ChannelDetails d;                     // free places too: the phone knows channels by their number
            getChannel(i, d);
            f.write((uint8_t *)d.name, 32); f.write(d.channel.secret, 32);
        }
        f.close();
    }
    bool rewriteMsgs() {          // beside the old file, so a power cut or a full disk leaves the old one
        const String tmp = String(msgFile) + ".neu";
        File f = LittleFS.open(tmp, "w");
        if (!f) return false;
        const size_t want = msgs.size() * sizeof(Msg);
        const bool ok = !want || f.write((const uint8_t *)msgs.data(), want) == want;
        f.close();
        if (!ok || !LittleFS.rename(tmp, msgFile)) { LittleFS.remove(tmp); Serial.println("[MeshCore] Nachrichten nicht neu geschrieben"); return false; }
        inFile = msgs.size();
        return true;
    }
    void loadMsgs() {
        File f = LittleFS.open(msgFile, "r");
        if (!f) return;
        const size_t n = f.size() / sizeof(Msg);
        bool tidy = f.size() % sizeof(Msg) != 0 || n > 2 * kKeep;
        PsVector<Msg> all(n);
        const size_t got = n ? f.read((uint8_t *)all.data(), n * sizeof(Msg)) / sizeof(Msg) : 0;
        f.close();
        all.resize(got);
        inFile = n;
        msgs.clear();
        uint32_t last = 0;
        size_t to = 0;
        for (auto &m : all) {
            if (!m.id) { tidy = true; continue; }
            m.from[sizeof m.from - 1] = 0; m.text[sizeof m.text - 1] = 0;
            if (m.id <= last) { tidy = true; m.id = last + 1; }
            last = m.id;
            if (m.state == Queued || m.state == Waiting) { m.state = Failed; tidy = true; }
            all[to++] = m;
        }
        all.resize(to);
        trimChats(all, kKeep);
        msgs.insert(msgs.end(), all.begin(), all.end());
        nextId = last + 1;
        if (tidy) rewriteMsgs();
    }
    void store(const Msg &m, bool append) {
        if (!keep) return;
        if (append && inFile >= kFile && rewriteMsgs()) return;
        File f = LittleFS.open(msgFile, append ? "a" : "r+");
        if (!f) return;
        if (append) { if (f.write((const uint8_t *)&m, sizeof m) == sizeof m) ++inFile; }
        else {                    // the file is ascending too, but keeps messages that RAM has dropped
            size_t lo = 0, hi = f.size() / sizeof m;
            uint32_t id = 0;
            auto look = [&](size_t i) { return f.seek(i * sizeof m) && f.read((uint8_t *)&id, 4) == 4; };
            while (lo < hi) { const size_t mid = (lo + hi) / 2; if (!look(mid)) break; if (id < m.id) lo = mid + 1; else hi = mid; }
            if (look(lo) && id == m.id && f.seek(lo * sizeof m)) f.write((const uint8_t *)&m, sizeof m);
        }
        f.close();
    }
    struct MarkHead { uint32_t magic, base; uint16_t size, count; uint32_t sum; };
    void loadMarks(const char *path) {          // after loadMsgs(); no file yet or damaged: everything stored counts as read
        const uint32_t newest = nextId - 1;
        marks = Marks{};
        marks.base = newest;
        File f = LittleFS.open(path, "r");
        if (!f) { marks.dirty = true; return; }
        MarkHead h;
        std::vector<Mark> in;
        bool ok = f.read((uint8_t *)&h, sizeof h) == sizeof h && h.magic == 0x3148434D && h.size == sizeof(Mark) && h.count <= 1000;
        if (ok) {
            in.resize(h.count);
            const size_t n = in.size() * sizeof(Mark);
            ok = (!n || f.read((uint8_t *)in.data(), n) == n) && sumOf(in.data(), n) == h.sum;
        }
        f.close();
        if (!ok) { Serial.println("[MeshCore] Chat-Angaben unlesbar, alles gilt als gelesen"); marks.dirty = true; return; }
        marks.list.swap(in);
        marks.base = h.base;
        marks.clamp(newest);
    }
    void saveMarks(const char *path) {
        marks.dirty = false;
        if (!keep) return;
        marks.prune(msgs);
        const String tmp = String(path) + ".neu";
        File f = LittleFS.open(tmp, "w");
        if (!f) return;
        const size_t n = marks.list.size() * sizeof(Mark);
        const MarkHead h{0x3148434D, marks.base, sizeof(Mark), (uint16_t)marks.list.size(), sumOf(marks.list.data(), n)};
        const bool ok = f.write((const uint8_t *)&h, sizeof h) == sizeof h && (!n || f.write((const uint8_t *)marks.list.data(), n) == n);
        f.close();
        if (!ok || !LittleFS.rename(tmp, path)) LittleFS.remove(tmp);
    }
    void loadBlocks() {
        blocks.clear();
        File f = LittleFS.open(blockFile, "r");
        if (!f) return;
        MarkHead h;
        PsVector<Blocked> in;
        bool ok = f.read((uint8_t *)&h, sizeof h) == sizeof h && h.magic == 0x3142434D && h.size == sizeof(Blocked) && h.count <= kBlockMax;
        if (ok) {
            in.resize(h.count);
            const size_t n = in.size() * sizeof(Blocked);
            ok = (!n || f.read((uint8_t *)in.data(), n) == n) && sumOf(in.data(), n) == h.sum;
        }
        f.close();
        if (!ok) { Serial.println("[MeshCore] Sperrliste unlesbar, beginnt leer"); return; }
        blocks.swap(in);
        for (auto &b : blocks) b.name[31] = 0;
    }
    bool saveBlocks() {
        if (!keep && blockFile == kBlocked) return true;       // simulation
        const String tmp = String(blockFile) + ".neu";
        File f = LittleFS.open(tmp, "w");
        if (!f) return false;
        const size_t n = blocks.size() * sizeof(Blocked);
        const MarkHead h{0x3142434D, 0, sizeof(Blocked), (uint16_t)blocks.size(), sumOf(blocks.data(), n)};
        const bool ok = f.write((const uint8_t *)&h, sizeof h) == sizeof h && (!n || f.write((const uint8_t *)blocks.data(), n) == n);
        f.close();
        if (ok && LittleFS.rename(tmp, blockFile)) return true;
        LittleFS.remove(tmp);
        return false;
    }
    bool isBlocked(const uint8_t *key, size_t n = 8) const {
        for (auto &b : blocks) if (!memcmp(b.pub, key, n)) return true;
        return false;
    }
    // The library adds everybody who introduces himself. Here: blocked ones never, others as fresh; and a full list
    // gives up the fresh contact not heard for longest before the library drops one that was kept.
    void onAdvertRecv(mesh::Packet *p, const mesh::Identity &id, uint32_t when, const uint8_t *data, size_t len) override {
        if (isBlocked(id.pub_key)) return;
        auto there = [&] { const ContactInfo *c = lookupContactByPubKey(id.pub_key, 32); return c && c->type != ADV_TYPE_NONE; };
        const bool before = there();
        if (!before && getNumContacts() >= MAX_CONTACTS) dropFresh();
        BaseChatMesh::onAdvertRecv(p, id, when, data, len);
        if (!before && there()) { marks.setFresh(id.pub_key, true); contactsDirty = true; ++rev; }
    }
    void dropFresh() {
        ContactInfo c, old{};
        bool any = false;
        for (auto it = startContactsIterator(); it.hasNext(this, c);)
            if (c.type != ADV_TYPE_NONE && !c.isFav() && marks.fresh(c.id.pub_key) && (!any || c.lastmod < old.lastmod)) { old = c; any = true; }
        ContactInfo *w = any ? lookupContactByPubKey(old.id.pub_key, 32) : nullptr;
        if (!w) return;
        onContactOverwrite(old.id.pub_key);
        removeContact(*w);
    }
    bool mentioned(const Msg &m) const { return !m.mine && mentions(m.text, name.c_str()); }
    unsigned recount() {          // groups that were left cannot be opened any more and do not count
        uint8_t keys[MAX_GROUP_CHANNELS][8];
        int groups = 0;
        ChannelDetails d;
        for (int i = 0; i < MAX_GROUP_CHANNELS; ++i) if (getChannel(i, d) && d.name[0]) channelKey(d.name, keys[groups++]);
        unsigned n = 0;
        for (auto &m : msgs) {
            if (m.mine) continue;
            const Mark *k = marks.find(m.direct, m.key);
            if (m.id <= (k ? k->read : marks.base) || (k && k->muted && !mentioned(m))) continue;
            bool there = m.direct;
            for (int i = 0; i < groups && !there; ++i) there = !memcmp(keys[i], m.key, 8);
            n += there;
        }
        return n;
    }
    void chatStep() {             // in the task, also while another tool has the radio
        if (counted != rev) { counted = rev; news = recount(); }
        if (!marks.dirty) marksAt = millis();
        else if (millis() - marksAt > 5000) { saveMarks(kMarks); marksAt = millis(); }
    }

    // ---- messages ----
    Msg &add(bool direct, const uint8_t key[8], const char *from, const char *text, State state, bool mine) {
        trimChats(msgs, kKeep - 1);
        Msg m{};
        m.id = nextId++; m.time = localNow(); m.direct = direct; m.state = state; m.mine = mine;
        memcpy(m.key, key, 8);
        cut(m.from, sizeof m.from, from);
        cut(m.text, sizeof m.text, text);
        if (!mine) { m.snr = (int8_t)rxSnr; }
        else { marks.readUpTo(direct, key, m.id); if (direct) marks.setFresh(key, false); }     // who answers has read, and keeps the contact
        msgs.push_back(m);
        ++rev;
        return msgs.back();
    }
    Msg *find(uint32_t id) {
        return findMsg(msgs, id);
    }
    void setState(uint32_t id, State s) {
        if (Msg *m = find(id)) { m->state = s; store(*m, false); ++rev; }
    }

    // ---- own private messages, one at a time ----
    uint32_t pending = 0, pendingTime = 0, acks[4] = {};
    bool quiet() { return !pending && !info.busy() && !_mgr->getOutboundTotal(); }   // L2: nothing on its way out
    const char *busyWhy() {
        return pending ? "Eigene Nachricht noch unterwegs, gleich nochmals versuchen"
             : info.busy() ? "Abfrage l\xC3\xA4uft noch, gleich nochmals versuchen" : "Uhr sendet gerade, gleich nochmals versuchen";
    }
    int attempt = 0;
    bool retry = false;
    void attemptSend() {
        Msg *m = find(pending);
        ContactInfo *c = m ? lookupContactByPubKey(m->key, 8) : nullptr;
        if (!c || attempt >= 4) { if (m) setState(pending, Failed); pending = 0; return; }
        if (attempt == 2) resetPathTo(*c);   // the known way does not answer: ask the whole net again
        uint32_t timeout = 0;
        sendingId = pending;
        const int rc = sendMessage(*c, pendingTime, attempt, m->text, acks[attempt], timeout);
        sendingId = 0;
        Serial.printf("[MeshCore] privat #%lu Versuch %d rc=%d Frist %lu ms\n", (unsigned long)pending, attempt + 1, rc, (unsigned long)timeout);
        if (rc == MSG_SEND_FAILED) { setState(pending, Failed); pending = 0; return; }
        if (m->state != Waiting) { m->state = Waiting; ++rev; }
    }
    void pump() {
        askTick();
        echoTick();
        if (retry) { retry = false; if (pending) { ++attempt; attemptSend(); } }
        if (pending) return;
        for (auto &m : msgs) if (m.direct && m.state == Queued) {
            pending = m.id; attempt = 0;
            memset(acks, 0, sizeof acks);
            lastDone = 0;
            pendingTime = getRTCClock()->getCurrentTimeUnique();
            attemptSend();
            break;
        }
    }
    bool say(int channel, const String &text, uint32_t stamp = 0) {   // stamp: given by the phone
        ChannelDetails d;
        if (!getChannel(channel, d) || !d.name[0]) return false;
        uint8_t key[8];
        channelKey(d.name, key);
        Msg &m = add(false, key, name.c_str(), text.c_str(), Sent, true);
        sendingId = m.id;
        const bool ok = sendGroupMessage(stamp ? stamp : getRTCClock()->getCurrentTimeUnique(), d.channel, name.c_str(), text.c_str(), text.length());
        sendingId = 0;
        if (!ok) m.state = Failed;
        store(m, true);
        return ok;
    }

    // ---- heard again = a repeater passed our message on ----
    struct Echo { uint8_t hash[MAX_HASH_SIZE]; uint32_t id, since; bool open; } echoes[8] = {};
    uint8_t echoAt = 0;
    uint32_t sendingId = 0, lastDone = 0;
    void remember(mesh::Packet *p) {
        if (!sendingId) return;
        p->calculatePacketHash(echoes[echoAt].hash);
        echoes[echoAt].id = sendingId;
        echoes[echoAt].since = millis(); echoes[echoAt].open = true;
        echoAt = (echoAt + 1) & 7;
    }
    void echoTick() {      // 30 s without an echo: the screen says so; a later echo takes it back
        for (auto &e : echoes) if (e.open && millis() - e.since >= 30000) {
            e.open = false;
            Msg *m = find(e.id);
            if (m && !m->direct && m->state == Sent && !m->repeats && !m->quiet) { m->quiet = 1; store(*m, false); ++rev; }
        }
    }
    // Swiss repeaters mostly drop packets without a region (meshcore.ch/regions, 29.12.2026): everything goes out
    // in region "ch", with 2-byte repeater hashes. Same code as TransportKey::calcTransportCode upstream.
    static uint16_t regionCode(const mesh::Packet *p, const uint8_t *key = nullptr) {
        uint8_t ch[16], buf[1 + MAX_PACKET_PAYLOAD], mac[32];
        if (!key) { mesh::Utils::sha256(ch, 16, (const uint8_t *)"#ch", 3); key = ch; }
        buf[0] = p->getPayloadType();
        memcpy(buf + 1, p->payload, p->payload_len);
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 16, buf, 1 + p->payload_len, mac);
        const uint16_t c = mac[0] | mac[1] << 8;
        return c == 0 ? 1 : c == 0xFFFF ? 0xFFFE : c;    // both values are reserved
    }
    void floodCh(mesh::Packet *p, uint32_t d = 0) {
        const uint8_t size = app.pathMode + 1;        // the phone may change region and path size, default "ch" and 2 bytes
        const uint8_t *key = unscoped ? nullptr : scopeOnceSet ? scopeOnce : app.scopeName[0] ? app.scopeKey : nullptr;
        if (!key) { sendFlood(p, d, size); return; }
        uint16_t codes[2] = {regionCode(p, key), 0};
        sendFlood(p, codes, d, size);
    }
    void sendFloodScoped(const ContactInfo &, mesh::Packet *p, uint32_t d) override { remember(p); floodCh(p, d); }
    void sendFloodScoped(const mesh::GroupChannel &, mesh::Packet *p, uint32_t d) override { remember(p); floodCh(p, d); }
    bool filterRecvFloodPacket(mesh::Packet *p) override {
        uint8_t h[MAX_HASH_SIZE];
        p->calculatePacketHash(h);
        for (auto &e : echoes) if (e.id && !memcmp(e.hash, h, sizeof h)) {
            if (Msg *m = find(e.id)) if (m->repeats < 255) { ++m->repeats; ++rev; if (m->quiet) { m->quiet = 0; store(*m, false); } }
            noteCarriers(e.id, p);
            Serial.printf("[MeshCore] #%lu weitergeleitet, %d Spruenge, %.0f dBm\n", (unsigned long)e.id, p->path_len & 63, rxRssi);
        }
        return false;
    }

    // ---- MeshCore callbacks ----
    void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override {
        rxSnr = snr; rxRssi = rssi;
        note(raw, len, rssi, snr);
        if (keep) Serial.printf("[MeshCore] RX %d B typ=%d %.0f dBm SNR %.1f\n", len, len ? (raw[0] >> PH_TYPE_SHIFT) & PH_TYPE_MASK : -1, rssi, snr);
        if (len > 0 && len + 3 <= (int)sizeof o) {
            o[0] = 0x88; o[1] = (int8_t)(snr * 4); o[2] = (int8_t)rssi;
            memcpy(o + 3, raw, len);
            toApp(o, len + 3);
        }
    }
    bool shouldAutoAddContactType(uint8_t type) const override { return !(app.manualAdd & 1) || (type <= 4 && (app.autoAdd >> type & 1)); }
    // 869.4-869.65 MHz allows 10 % duty cycle (BAKOM RIR1008-09), MeshCore's own default would be 50 %.
    float getAirtimeBudgetFactor() const override { return 1.0f / UltraTx::meshDuty - 1.0f; }
    unsigned long getDutyCycleWindowMs() const override { return UltraTx::meshWindowMs; }
    bool shouldOverwriteWhenFull() const override { return app.autoAdd & 1; }
    uint8_t getAutoAddMaxHops() const override { return app.autoAddHops; }
    void onContactOverwrite(const uint8_t *key) override { marks.setFresh(key, false); keyPush(0x8F, key); }
    void onContactsFull() override { const uint8_t b = 0x90; toApp(&b, 1); }
    void onDiscoveredContact(ContactInfo &c, bool isNew, uint8_t path, const uint8_t *way) override {   // isNew: not in the contact list
        Peer p{};
        memcpy(p.key, c.id.pub_key, 8);
        cut(p.name, sizeof p.name, c.name);
        p.type = c.type; p.heard = localNow(); p.hops = path & 63; p.rssi = (int16_t)rxRssi; p.snr = (int8_t)rxSnr;
        memcpy(p.pub, c.id.pub_key, 32);
        p.hashSize = (path >> 6) + 1; p.lat = c.gps_lat; p.lon = c.gps_lon;
        if (way && p.hops * p.hashSize <= (int)sizeof p.way) memcpy(p.way, way, p.hops * p.hashSize);
        heardDirty = true;
        const int32_t skew = (int32_t)(c.last_advert_timestamp - utcNow());
        if (keep) Serial.printf("[MeshCore] Geraet typ=%d Spruenge=%d Uhr %+ld s\n", p.type, p.hops, (long)skew);
        size_t i = 0;
        while (i < heard.size() && memcmp(heard[i].key, p.key, 8)) ++i;
        if (i < heard.size()) heard[i] = p;
        else {
            if (heard.size() >= kHeard) {
                size_t old = 0;
                for (size_t k = 1; k < heard.size(); ++k) if (heard[k].heard < heard[old].heard) old = k;
                heard.erase(heard.begin() + old);
            }
            heard.push_back(p);
        }
        if (!isNew) contactsDirty = true;
        appAdvert(c, isNew, path, way);
        ++rev;
    }
    ContactInfo *processAck(const uint8_t *data) override {
        uint32_t crc;
        memcpy(&crc, data, 4);
        if (!crc) return nullptr;
        if (ContactInfo *c = appAck(crc)) return c;
        const uint32_t id = pending ? pending : lastDone;
        if (!id) return checkConnectionsAck(data);
        for (uint32_t a : acks) if (a == crc) {
            Msg *m = find(id);
            ContactInfo *c = m ? lookupContactByPubKey(m->key, 8) : nullptr;
            if (m && m->state != Confirmed) { setState(id, Confirmed); Serial.printf("[MeshCore] #%lu bestaetigt\n", (unsigned long)id); }
            lastDone = id; pending = 0; retry = false;
            return c;
        }
        return checkConnectionsAck(data);
    }
    void onSendTimeout() override {
        retry = true;
        if (!pending && appLast) { setState(appLast, Failed); appLast = 0; }   // the phone repeats by itself
    }   // handled in pump(): the base class clears its timer after this call
    void onContactPathUpdated(const ContactInfo &c) override { contactsDirty = true; keyPush(0x81, c.id.pub_key); }
    struct Seen { uint8_t key[4]; uint32_t time, text; } seen[12] = {};
    uint8_t seenAt = 0;
    void onMessageRecv(const ContactInfo &c, mesh::Packet *p, uint32_t when, const char *text) override { incoming(c, p, when, TXT_TYPE_PLAIN, nullptr, text); }
    void incoming(const ContactInfo &c, mesh::Packet *p, uint32_t when, uint8_t type, const uint8_t *signer, const char *text) {
        if (isBlocked(c.id.pub_key) || (signer && isBlocked(signer, 4))) return;     // also what a blocked person writes in a room
        markConnectionActive(c);
        Seen s{};
        memcpy(s.key, c.id.pub_key, 4);
        s.time = when;
        mesh::Utils::sha256((uint8_t *)&s.text, 4, (const uint8_t *)text, strlen(text));
        for (auto &o : seen) if (!memcmp(&o, &s, sizeof s)) return;   // same message once more, the sender missed our answer
        seen[seenAt] = s;
        seenAt = (seenAt + 1) % 12;
        char from[32];
        cut(from, sizeof from, c.name);
        if (signer) {                 // a room passes on what others wrote, signer = first 4 bytes of their key
            const ContactInfo *w = lookupContactByPubKey(signer, 4);
            snprintf(from, sizeof from, "%02x%02x%02x%02x", signer[0], signer[1], signer[2], signer[3]);
            if (w) cut(from, sizeof from, w->name);
            else for (auto &h : heard) if (!memcmp(h.key, signer, 4)) cut(from, sizeof from, h.name);
        }
        Msg &m = add(true, c.id.pub_key, from, text, Received, false);
        m.hops = p->isRouteFlood() ? p->path_len & 63 : 0;
        store(m, true);
        appPrivate(c, type, p, when, signer, text);
        const Mark *k = marks.find(true, c.id.pub_key);
        if (keep && !(k && k->muted)) ultraHapticTick();
    }
    void onCommandDataRecv(const ContactInfo &c, mesh::Packet *p, uint32_t when, const char *text) override { markConnectionActive(c); appPrivate(c, TXT_TYPE_CLI_DATA, p, when, nullptr, text); }
    void onCLICommandRecv(const ContactInfo &c, mesh::Packet *p, uint32_t when, const char *text, char *) override { appPrivate(c, TXT_TYPE_CLI_COMMAND, p, when, nullptr, text); }   // only shown, no remote control
    void onSignedMessageRecv(const ContactInfo &c, mesh::Packet *p, uint32_t when, const uint8_t *signer, const char *text) override { incoming(c, p, when, TXT_TYPE_SIGNED_PLAIN, signer, text); }
    void onChannelMessageRecv(const mesh::GroupChannel &ch, mesh::Packet *p, uint32_t when, const char *text) override {
        const int i = findChannelIdx(ch);
        ChannelDetails d;
        if (i < 0 || !getChannel(i, d)) return;
        uint8_t key[8];
        channelKey(d.name, key);
        appChannel(i, p, when, text);
        const char *colon = strstr(text, ": ");
        char from[32] = "?";
        if (colon && colon - text < 32) { memcpy(from, text, colon - text); from[colon - text] = 0; text = colon + 2; }
        Msg &m = add(false, key, from, text, Received, false);
        m.hops = p->isRouteFlood() ? p->path_len & 63 : 0;
        store(m, true);
        const Mark *k = marks.find(false, key);
        if (keep && !(k && k->muted) && mentioned(m)) ultraHapticTick();      // groups vibrate only when I am mentioned
    }
    uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override { return 0; }
    uint32_t calcFloodTimeoutMillisFor(uint32_t air) const override { return 500 + 16 * air; }
    uint32_t calcDirectTimeoutMillisFor(uint32_t air, uint8_t path) const override { return 500 + (air * 6 + 250) * ((path & 63) + 1); }
    int calcRxDelay(float, uint32_t) const override { return 0; }
};

template <class R> struct Core {
    R radio;
    Millis ms; Clock rtc; Rng rng; SimpleMeshTables tables; StaticPoolPacketManager pool;
    Node node;
    template <class A> Core(A &a, bool store) : radio(a), pool(20), node(radio, ms, rng, rtc, pool, tables, store) {}
    template <class A> static Core *make(A &a, bool store) {
        void *p = heap_caps_malloc(sizeof(Core), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? new (p) Core(a, store) : nullptr;
    }
    static void drop(Core *c) { if (c) { c->~Core(); heap_caps_free(c); } }
};
static Core<Sx> *core = nullptr;
static TaskHandle_t task = nullptr;
static volatile bool quit = false, done = true;
static uint32_t began = 0;
static volatile unsigned stackFree = 0;

// Sub-GHz and the other LoRa tools use the same chip. They hold it (RadioHold), the task parks: chip closed,
// messages and contacts stay. 1.5 s after the last hold the task opens the chip again, on failure every 30 s.
static std::atomic<int> holds{0};
static std::atomic<bool> parked{true};
static std::atomic<uint32_t> nextOpen{0};
static void park() {
    for (const uint32_t t = millis(); core->radio.sending() && millis() - t < 4000; delay(5)) { Lock l; core->node.loop(); }
    { Lock l; core->radio.attach(nullptr); }
    ultraMeshRadioClose();
    parked = true;
    Serial.println("[MeshCore] Pause, Funkchip frei");
}
static void unpark() {
    parked = false;
    if (holds > 0) { parked = true; return; }   // a tool came first
    SX1262 *r = ultraMeshRadioOpen(true);
    if (!r) { nextOpen = millis() + 30000; parked = true; return; }
    Lock l;
    core->radio.attach(r);
    core->node.wantPower = core->node.app.power != 20;
    Serial.println("[MeshCore] hoert wieder");
}
RadioHold::RadioHold() {
    ++holds;
    while (!done && !parked) delay(5);
}
RadioHold::~RadioHold() { nextOpen = millis() + 1500; --holds; }

// Bluetooth on/off and the commands of the phone; also while another tool has the radio chip (packets wait then).
static void phoneStep() {
    char name[32];
    { Lock l; strlcpy(name, core->node.name.c_str(), sizeof name); }
    static UltraPhone::State shown = UltraPhone::Off;
    UltraPhone::service(phoneOn, name, phoneOn ? phonePin() : 0);
    if (UltraPhone::state() != shown) { shown = UltraPhone::state(); ++rev; }
    Lock l;
    core->node.appLoop();
}
static void run(void *) {
    uint32_t saved = millis(), savedHeard = saved;
    while (!quit) {
        phoneStep();
        { Lock l; core->node.chatStep(); }
        if (holds > 0) { if (!parked) park(); vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        if (parked) { if (int32_t(millis() - nextOpen) >= 0) unpark(); else vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        {
            Lock l;
            core->node.loop();
            core->node.pump();
            if (core->node.wantPower && core->radio.power(core->node.app.power)) core->node.wantPower = false;
            if (core->node.contactsDirty && millis() - saved > (screenOpen ? 60000u : 600000u)) { core->node.saveContacts(); saved = millis(); }
            if (core->node.keep && core->node.heardDirty && millis() - savedHeard > 600000u) { core->node.saveHeard(kHeardFile); savedHeard = millis(); }
        }
        stackFree = uxTaskGetStackHighWaterMark(nullptr);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    UltraPhone::service(false, "", 0);
    { Lock l; if (core->node.marks.dirty) core->node.saveMarks(kMarks); if (core->node.contactsDirty) core->node.saveContacts(); if (core->node.keep && core->node.heardDirty) core->node.saveHeard(kHeardFile); }
    done = true;
    vTaskDelete(nullptr);
}

static String storedName() {
    File f = LittleFS.open("/lora_settings.json", "r");
    JsonDocument doc;
    if (f) { deserializeJson(doc, f); f.close(); }
    String n = doc["LoRa_Name"] | "";
    n.trim();
    if (!n.length() || n == "BruceTest") n = "Liri Watch";
    char b[24];
    cut(b, sizeof b, n.c_str());
    return b;
}
// The ESP32 generator has no noise source while Wi-Fi and Bluetooth are off, so the key also takes the
// radio's own noise.
static bool newIdentity(Node &n, SX1262 &r) {
    uint8_t mix[96];
    esp_fill_random(mix, 32);
    for (int i = 32; i < 96; ++i) mix[i] = r.randomByte();
    int distinct = 0;
    for (int i = 33; i < 96; ++i) distinct += mix[i] != mix[i - 1];
    if (distinct < 40) return false;     // stuck radio: rather no key than a weak one
    struct Seeded : mesh::RNG {
        uint8_t *m; uint32_t turn = 0;
        void random(uint8_t *d, size_t n) override {
            while (n) {
                uint8_t h[32];
                ++turn;
                mesh::Utils::sha256(h, 32, m, 96, (const uint8_t *)&turn, 4);
                const size_t k = min<size_t>(n, 32);
                memcpy(d, h, k); d += k; n -= k;
            }
        }
    } rng;
    rng.m = mix;
    do n.self_id = mesh::LocalIdentity(&rng); while (n.self_id.pub_key[0] == 0x00 || n.self_id.pub_key[0] == 0xFF);
    memset(mix, 0, sizeof mix);
    return n.saveIdentity();
}

const char *start(bool quiet) {
    if (core) return nullptr;
    SX1262 *r = ultraMeshRadioOpen(quiet);
    if (!r) return "Funkchip startet nicht";
    if (!LittleFS.exists(kDir)) LittleFS.mkdir(kDir);
    core = Core<Sx>::make(*r, true);
    if (!core) { ultraMeshRadioClose(); return "Speicher knapp"; }
    Node &n = core->node;
    const char *why = nullptr;
    // an existing but unreadable key is never replaced silently: others know the watch by it
    if (LittleFS.exists(kId)) { if (!n.loadIdentity()) why = "Eigener Schl\xC3\xBCssel unlesbar"; }
    else if (!newIdentity(n, *r)) why = "Schl\xC3\xBCssel nicht erstellt";
    if (!why) {
        n.name = storedName();
        n.loadApp();
        n.wantPower = n.app.power != 20;
        phoneOn = phone();
        n.loadContacts();
        n.loadHeard(kHeardFile);
        n.loadChannels();
        n.loadMsgs();
        n.loadMarks(kMarks);
        n.loadBlocks();
        counted = 0;
        n.begin();
        quit = false; parked = false; done = false; began = millis();
        if (xTaskCreatePinnedToCore(run, "MeshCore", 10240, nullptr, 2, &task, 0) != pdPASS) { done = true; parked = true; why = "Speicher knapp"; }
    }
    if (why) { Core<Sx>::drop(core); core = nullptr; ultraMeshRadioClose(); }
    else Serial.printf("[MeshCore] laeuft: Kontakte=%d Nachrichten=%u intern frei=%u groesster=%u\n", n.getNumContacts(), (unsigned)n.msgs.size(),
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return why;
}
void stop() {
    if (!core) return;
    quit = true;
    while (!done) delay(5);
    Lock l;
    if (!parked) ultraMeshRadioClose();
    parked = true;
    Core<Sx>::drop(core);
    core = nullptr; task = nullptr;
    Serial.println("[MeshCore] beendet");
}
bool running() { return core != nullptr; }
bool listening() { return core && !parked; }
bool background() { Preferences p; const bool on = p.begin("ultra-ui", true) && p.getBool("meshBg", false); p.end(); return on; }
bool setBackground(bool on) { Preferences p; const bool ok = p.begin("ultra-ui", false) && p.putBool("meshBg", on) == 1; p.end(); return ok; }
bool phone() { Preferences p; const bool on = p.begin("ultra-ui", true) && p.getBool("meshBle", false); p.end(); return on; }
bool setPhone(bool on) {
    Preferences p;
    const bool ok = p.begin("ultra-ui", false) && p.putBool("meshBle", on) == 1;
    p.end();
    if (ok) phoneOn = on;
    return ok;
}
bool setPhonePin(uint32_t pin) { Preferences p; const bool ok = p.begin("ultra-ui", false) && p.putUInt("meshPin", pin) == 4; p.end(); return ok; }
uint32_t pin() { return phonePin(); }
const char *phoneText() {
    if (!phoneOn) return "Aus";
    switch (UltraPhone::state()) {
        case UltraPhone::Connected: return "Verbunden";
        case UltraPhone::Pairing: return "Koppelt";
        case UltraPhone::Ready: return "Bereit";
        case UltraPhone::Wifi: return "Pause, WLAN an";
        case UltraPhone::NoMemory: return "Speicher knapp";
        default: return "Startet";
    }
}
void autostart() {
    if (!(background() || phone()) || !LittleFS.exists(kId)) return;
    if (const char *e = start(true)) Serial.printf("[MeshCore] Autostart: %s\n", e);
}
void screen(bool open) { screenOpen = open; }
unsigned unread() { return news; }
void testUnread(unsigned n) { news = n; }
uint32_t revision() { return rev; }
String myName() { Lock l; return core ? core->node.name : storedName(); }
void setName(const String &name) {
    File f = LittleFS.open("/lora_settings.json", "r");
    JsonDocument doc;
    if (f) { deserializeJson(doc, f); f.close(); }
    doc["LoRa_Name"] = name;
    if ((f = LittleFS.open("/lora_settings.json", "w"))) { serializeJson(doc, f); f.close(); }
    Lock l;
    if (core) core->node.name = storedName();
}
std::vector<Channel> channels() {
    std::vector<Channel> out;
    Lock l;
    ChannelDetails d;
    if (core) for (int i = 0; i < MAX_GROUP_CHANNELS; ++i) if (core->node.getChannel(i, d) && d.name[0]) {
        Channel c;
        channelKey(d.name, c.key);
        memcpy(c.name, d.name, 32);
        out.push_back(c);
    }
    return out;
}
static int channelAt(const uint8_t key[8]) {
    ChannelDetails d;
    uint8_t k[8];
    for (int i = 0; i < MAX_GROUP_CHANNELS; ++i) if (core->node.getChannel(i, d) && d.name[0]) { channelKey(d.name, k); if (!memcmp(k, key, 8)) return i; }
    return -1;
}
static void changed();
const char *addChannel(const String &name, const String &hex) {
    Lock l;
    if (!core) return "MeshCore l\xC3\xA4uft nicht";
    if (!name.length() || name.length() > 31) return "Name: 1 bis 31 Zeichen";
    ChannelDetails d{}, old;
    strcpy(d.name, name.c_str());
    uint8_t key[8];
    channelKey(d.name, key);
    if (channelAt(key) >= 0) return "Kanal gibt es schon";
    if (!hex.length()) {
        if (name[0] != '#') return "Schl\xC3\xBCssel fehlt";
        mesh::Utils::sha256(d.channel.secret, 16, (const uint8_t *)name.c_str(), name.length());
    } else if ((hex.length() != 32 && hex.length() != 64) || !mesh::Utils::fromHex(d.channel.secret, hex.length() / 2, hex.c_str()))
        return "Schl\xC3\xBCssel: 32 Zeichen 0-9, a-f";
    for (int i = 1; i < MAX_GROUP_CHANNELS; ++i) if (core->node.getChannel(i, old) && !old.name[0]) {
        core->node.setChannel(i, d);
        core->node.saveChannels();
        changed();
        return nullptr;
    }
    return "Alle Kan\xC3\xA4le belegt";
}
static const char *failed = "";
static const char *kOff = "MeshCore ist aus", *kGone = "Nicht mehr vorhanden", *kStore = "Speichern fehlgeschlagen";
static bool fail(const char *why) { failed = why; return false; }
const char *failReason() { return failed; }
bool removeChannel(const uint8_t key[8]) {
    Lock l;
    if (!core) return fail(kOff);
    const int i = channelAt(key);
    if (i < 1) return fail(i ? kGone : "Der \xC3\xB6""ffentliche Kanal bleibt");     // the public channel stays
    core->node.setChannel(i, ChannelDetails{});
    core->node.saveChannels();
    changed();
    return true;
}
std::vector<Peer> peers(bool people) {
    std::vector<Peer> out;
    Lock l;
    if (!core) return out;
    if (!people) { for (auto &p : core->node.heard) if (p.type != ADV_TYPE_CHAT) out.push_back(p); }
    else {
        ContactInfo c;
        const int32_t offset = (int32_t)(localNow() - utcNow());
        for (auto it = core->node.startContactsIterator(); it.hasNext(&core->node, c);) {
            if (c.type != ADV_TYPE_CHAT && c.type != ADV_TYPE_ROOM) continue;   // the phone may also store repeaters
            Peer p{};
            memcpy(p.key, c.id.pub_key, 8);
            memcpy(p.pub, c.id.pub_key, 32);
            memcpy(p.name, c.name, 32);
            p.type = c.type; p.heard = c.lastmod + offset; p.hops = 255;
            for (auto &h : core->node.heard) if (!memcmp(h.key, p.key, 8)) { p.hops = h.hops; p.rssi = h.rssi; p.snr = h.snr; }
            out.push_back(p);
        }
    }
    std::sort(out.begin(), out.end(), [](const Peer &a, const Peer &b) { return a.heard > b.heard; });
    return out;
}
std::vector<Msg> messages(bool direct, const uint8_t key[8]) {
    std::vector<Msg> out;
    Lock l;
    if (core) for (auto m = core->node.msgs.rbegin(); m != core->node.msgs.rend() && out.size() < 100; ++m)
        if (m->direct == direct && !memcmp(m->key, key, 8)) out.push_back(*m);
    return out;
}
bool lastMessage(bool direct, const uint8_t key[8], Msg &out) {
    Lock l;
    if (core) for (auto m = core->node.msgs.rbegin(); m != core->node.msgs.rend(); ++m)
        if (m->direct == direct && !memcmp(m->key, key, 8)) { out = *m; return true; }
    return false;
}
// ---- chats and contacts for the screens ----
static bool openGroup(const ChannelDetails &d, int i) {    // everybody can work out the key from "#name"
    uint8_t k[32] = {};
    mesh::Utils::sha256(k, 16, (const uint8_t *)d.name, strlen(d.name));
    return !i || (d.name[0] == '#' && !memcmp(k, d.channel.secret, 32));
}
std::vector<Chat> chats() {
    std::vector<Chat> out;
    Lock l;
    if (!core) return out;
    Node &n = core->node;
    ChannelDetails d;
    for (int i = 0; i < MAX_GROUP_CHANNELS; ++i) if (n.getChannel(i, d) && d.name[0]) {
        Chat c{};
        channelKey(d.name, c.key);
        memcpy(c.name, d.name, 32);
        c.known = true; c.open = openGroup(d, i); c.removable = i > 0;
        out.push_back(c);
    }
    for (auto &m : n.msgs) {
        Chat *c = nullptr;
        for (auto &x : out) if (x.direct == bool(m.direct) && !memcmp(x.key, m.key, 8)) { c = &x; break; }
        if (!c) {
            if (!m.direct) continue;       // the group was left
            Chat x{};
            memcpy(x.key, m.key, 8);
            x.direct = true;
            out.push_back(x);
            c = &out.back();
        }
        if (m.direct && !m.mine) memcpy(c->name, m.from, 32);   // replaced below while the contact is known
        ++c->count;
        c->last = m;
        if (m.mine || m.id <= n.marks.read(m.direct, m.key)) continue;
        if (!c->unread++) c->firstUnread = m.id;
        c->mentions += n.mentioned(m);
    }
    for (auto &c : out) {
        const Mark *k = n.marks.find(c.direct, c.key);
        c.blocked = c.direct && n.isBlocked(c.key);
        c.pinned = k && k->pinned; c.muted = k && k->muted;
        if (!c.direct) continue;
        if (const ContactInfo *w = n.lookupContactByPubKey(c.key, 8)) {
            c.known = true; c.fresh = n.marks.fresh(c.key); c.room = w->type == ADV_TYPE_ROOM; c.pinned = w->isFav();
            memcpy(c.name, w->name, 32);
        } else c.pinned = false;
        if (!c.name[0]) snprintf(c.name, sizeof c.name, "%02x%02x%02x%02x", c.key[0], c.key[1], c.key[2], c.key[3]);
    }
    std::stable_sort(out.begin(), out.end(), [](const Chat &a, const Chat &b) { return a.pinned != b.pinned ? a.pinned : a.last.id > b.last.id; });
    return out;
}
std::vector<Contact> contacts() {
    std::vector<Contact> out;
    for (auto &p : peers(true)) { Contact c{}; c.peer = p; out.push_back(c); }
    Lock l;
    if (!core) return out;
    Node &n = core->node;
    for (auto &c : out) {
        if (const ContactInfo *w = n.lookupContactByPubKey(c.peer.pub, 32)) c.favourite = w->isFav();
        c.fresh = n.marks.fresh(c.peer.key);
        const uint32_t read = n.marks.read(true, c.peer.key);
        for (auto &m : n.msgs) if (m.direct && !memcmp(m.key, c.peer.key, 8)) { ++c.count; c.unread += !m.mine && m.id > read; }
    }
    std::stable_sort(out.begin(), out.end(), [](const Contact &a, const Contact &b) {
        return a.favourite != b.favourite ? a.favourite : strcasecmp(a.peer.name, b.peer.name) < 0; });
    return out;
}
static void changed() { ++rev; news = core->node.recount(); }     // under the lock
bool markRead(bool direct, const uint8_t key[8], uint32_t upTo) {
    Lock l;
    if (!core) return false;
    const uint32_t newest = core->node.nextId - 1;
    if (core->node.marks.readUpTo(direct, key, upTo && upTo < newest ? upTo : newest)) changed();
    return true;
}
void markAllRead() {
    Lock l;
    if (!core) return;
    Marks &m = core->node.marks;
    m.base = core->node.nextId - 1;
    for (auto &k : m.list) k.read = m.base;
    m.dirty = true;
    changed();
}
bool setPinned(bool direct, const uint8_t key[8], bool on) {
    Lock l;
    if (!core) return fail(kOff);
    Node &n = core->node;
    if (direct) {
        ContactInfo *c = n.lookupContactByPubKey(key, 8);
        if (!c) return fail(kGone);
        c->flags = on ? c->flags | 1 : c->flags & ~1;
        n.saveContacts();
        if (on) n.marks.setFresh(key, false);
    } else {
        if (channelAt(key) < 0) return fail(kGone);
        n.marks.at(false, key).pinned = on;
        n.marks.dirty = true;
    }
    changed();
    return true;
}
bool setMuted(bool direct, const uint8_t key[8], bool on) {
    Lock l;
    if (!core) return fail(kOff);
    core->node.marks.at(direct, key).muted = on;
    core->node.marks.dirty = true;
    changed();
    return true;
}
bool clearChat(bool direct, const uint8_t key[8]) {
    Lock l;
    if (!core) return fail(kOff);
    Node &n = core->node;
    if (n.quiet() == false && direct) return fail(n.busyWhy());     // a message of this kind is on its way
    auto &v = n.msgs;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Msg &m) { return m.direct == direct && !memcmp(m.key, key, 8); }), v.end());
    const bool ok = !n.keep || n.rewriteMsgs();
    changed();
    return ok || fail(kStore);
}
bool removeContact(const uint8_t key[8]) {
    Lock l;
    if (!core) return fail(kOff);
    if (!core->node.quiet()) return fail(core->node.busyWhy());
    ContactInfo *c = core->node.lookupContactByPubKey(key, 8);
    if (!c || !core->node.removeContact(*c)) return fail(kGone);
    core->node.marks.setFresh(key, false);
    core->node.saveContacts();
    changed();
    return true;
}
bool keepContact(const uint8_t key[8]) {
    Lock l;
    if (!core) return fail(kOff);
    if (!core->node.lookupContactByPubKey(key, 8)) return fail(kGone);
    core->node.marks.setFresh(key, false);
    changed();
    return true;
}
bool blockContact(const uint8_t key[8], bool alsoMessages) {
    Lock l;
    if (!core) return fail(kOff);
    Node &n = core->node;
    if (!n.quiet()) return fail(n.busyWhy());
    ContactInfo *c = n.lookupContactByPubKey(key, 8);
    if (!n.isBlocked(key)) {                 // stored first: a power cut may leave the contact, but never lose the block
        if (n.blocks.size() >= kBlockMax) return fail("Sperrliste ist voll");
        Blocked b{};
        memcpy(b.pub, key, 8);
        b.type = 1; b.since = localNow();
        for (auto &m : n.msgs) if (m.direct && !m.mine && !memcmp(m.key, key, 8)) memcpy(b.name, m.from, 32);
        if (c) { memcpy(b.pub, c->id.pub_key, 32); cut(b.name, sizeof b.name, c->name); b.type = c->type; }
        n.blocks.push_back(b);
        if (!n.saveBlocks()) { n.blocks.pop_back(); return fail(kStore); }
    }
    if (c) { n.removeContact(*c); n.saveContacts(); }
    const size_t was = n.heard.size();
    n.heard.erase(std::remove_if(n.heard.begin(), n.heard.end(), [&](const Peer &p) { return !memcmp(p.key, key, 8); }), n.heard.end());
    if (n.heard.size() != was) n.heardDirty = true;
    n.marks.setFresh(key, false);
    n.marks.readUpTo(true, key, n.nextId - 1);
    changed();
    return !alsoMessages || clearChat(true, key);
}
std::vector<Blocked> blocked() {
    std::vector<Blocked> out;
    Lock l;
    if (core) out.assign(core->node.blocks.rbegin(), core->node.blocks.rend());
    return out;
}
bool unblock(const uint8_t key[8]) {
    Lock l;
    if (!core) return fail(kOff);
    Node &n = core->node;
    for (size_t i = 0; i < n.blocks.size(); ++i) if (!memcmp(n.blocks[i].pub, key, 8)) {
        const Blocked b = n.blocks[i];
        bool whole = false;
        for (int k = 8; k < 32; ++k) whole |= b.pub[k] != 0;
        if (whole && !n.lookupContactByPubKey(b.pub, 32)) {
            ContactInfo c{};
            memcpy(c.id.pub_key, b.pub, 32);
            memcpy(c.name, b.name, 32);
            c.type = b.type; c.out_path_len = OUT_PATH_UNKNOWN; c.lastmod = utcNow();
            if (!n.addContact(c)) return fail("Kontaktliste ist voll");
            n.saveContacts();
        }
        n.blocks.erase(n.blocks.begin() + i);
        const bool ok = n.saveBlocks();
        if (!ok) n.blocks.insert(n.blocks.begin() + i, b);
        changed();
        return ok || fail(kStore);
    }
    return fail(kGone);
}
static String hexText(const uint8_t *b, size_t n) {
    String s;
    char h[3];
    while (n--) { snprintf(h, sizeof h, "%02x", *b++); s += h; }
    return s;
}
const char *newGroup(const String &name) {
    if (name.startsWith("#")) return "Name ohne # beginnen";   // "#name" is a group everybody can join
    uint8_t mix[PRV_KEY_SIZE + PUB_KEY_SIZE + 36] = {}, k[16];
    {
        Lock l;
        if (!core) return "MeshCore l\xC3\xA4uft nicht";
        // esp_fill_random alone is weak while Wi-Fi and Bluetooth are off: the own secret key makes it unguessable
        core->node.self_id.writeTo(mix, PRV_KEY_SIZE + PUB_KEY_SIZE);
    }
    esp_fill_random(mix + sizeof mix - 36, 32);
    const uint32_t now = micros();
    memcpy(mix + sizeof mix - 4, &now, 4);
    mesh::Utils::sha256(k, 16, mix, sizeof mix, (const uint8_t *)name.c_str(), name.length());
    memset(mix, 0, sizeof mix);
    return addChannel(name, hexText(k, 16));
}
String channelLink(const uint8_t key[8]) {
    Lock l;
    ChannelDetails d;
    const int i = core ? channelAt(key) : -1;
    if (i < 0 || !core->node.getChannel(i, d)) return "";
    bool wide = false;
    for (int k = 16; k < 32; ++k) wide |= d.channel.secret[k] != 0;
    return "meshcore://channel/add?name=" + String(urlText(d.name).c_str()) + "&secret=" + hexText(d.channel.secret, wide ? 32 : 16);
}
String myLink() {
    Lock l;
    if (!core) return "";
    return "meshcore://contact/add?name=" + String(urlText(core->node.name.c_str()).c_str()) + "&public_key=" + hexText(core->node.self_id.pub_key, 32) + "&type=1";
}

size_t maxText(bool direct) { return direct ? 150 : MAX_TEXT_LEN - 2 - myName().length(); }
const char *send(bool direct, const uint8_t key[8], const String &text) {
    Lock l;
    if (!core) return "MeshCore l\xC3\xA4uft nicht";
    if (!text.length()) return "Kein Text";
    if (text.length() > maxText(direct)) return "Text zu lang";
    if (direct) {
        if (!core->node.lookupContactByPubKey(key, 8)) return "Kontakt fehlt";
        core->node.store(core->node.add(true, key, core->node.name.c_str(), text.c_str(), Queued, true), true);
        return nullptr;
    }
    const int i = channelAt(key);
    return i < 0 ? "Kanal fehlt" : core->node.say(i, text) ? nullptr : "Nicht gesendet";
}
const char *advert(bool wide) {
    Lock l;
    if (!core) return "MeshCore l\xC3\xA4uft nicht";
    mesh::Packet *p = core->node.createSelfAdvert(core->node.name.c_str());
    if (!p) return "Nicht gesendet";
    if (wide) core->node.floodCh(p); else core->node.sendZeroHop(p);
    return nullptr;
}
Stats stats() {
    Stats s{};
    Lock l;
    if (!core) return s;
    s.rx = core->radio.nRx; s.bad = core->radio.nBad; s.tx = core->radio.nTx; s.txFail = core->radio.nFail;
    s.airMs = core->node.getTotalAirTime(); s.minutes = (millis() - began) / 60000;
    s.noise = core->radio.getNoiseFloor(); s.lastRssi = (int)core->radio.rssi; s.lastSnr = (int)core->radio.snr;
    s.stackFree = stackFree; s.contacts = core->node.getNumContacts();
    for (int i = 0; i < 4; ++i) snprintf(s.self + 2 * i, 3, "%02x", core->node.self_id.pub_key[i]);
    return s;
}

std::vector<Packet> packets() {
    std::vector<Packet> out;
    Lock l;
    if (!core) return out;
    const uint32_t end = core->node.logNext, n = min<uint32_t>(end - 1, kPackets);
    out.reserve(n);
    for (uint32_t i = 1; i <= n; ++i) out.push_back(core->node.log[(end - i) % kPackets]);
    return out;
}
void packetCounts(uint32_t out[16]) { Lock l; if (core) memcpy(out, core->node.counts, sizeof core->node.counts); else memset(out, 0, 64); }
uint32_t packetRevision() { return packetRev; }
Match relay(const uint8_t *hash, size_t bytes) {
    Match m;
    if (bytes < 1 || bytes > 4) return m;
    {
        Lock l;
        if (core) for (auto &p : core->node.heard) if ((p.type == ADV_TYPE_REPEATER || p.type == ADV_TYPE_ROOM) && !memcmp(p.key, hash, bytes)) {
            Relay r{};
            memcpy(r.key, p.key, 4); memcpy(r.name, p.name, 32);
            r.lat = p.lat; r.lon = p.lon; r.type = p.type;
            addMatch(m, r);
        }
    }
    static const RelayTable table(kMeshRelays, sizeof kMeshRelays);
    table.find(hash, bytes, m);
    return m;
}
const char *discover() {
    Lock l;
    if (!core) return "MeshCore l\xC3\xA4uft nicht";
    if (parked) return "Funk ist gerade belegt";
    return core->node.seek() ? nullptr : "Nicht gesendet";
}
bool discovering() { Lock l; return core && core->node.seekTag && millis() - core->node.seekAt < 15000; }
std::vector<Nearby> nearby() {
    std::vector<Nearby> out;
    Lock l;
    if (core) out.assign(core->node.near1.begin(), core->node.near1.end());
    std::sort(out.begin(), out.end(), [](const Nearby &a, const Nearby &b) { return a.snrOut > b.snrOut; });
    return out;
}
const char *ask(const uint8_t pub[32], bool direct) {
    Lock l;
    if (!core) return "MeshCore l\xC3\xA4uft nicht";
    if (parked) return "Funk ist gerade belegt";
    return core->node.askStart(pub, direct) ? nullptr : "Nicht gesendet";
}
RepeaterInfo asked() { Lock l; return core ? core->node.info : RepeaterInfo(); }
std::vector<uint8_t> carriers(uint32_t id, int &size) {
    std::vector<uint8_t> out;
    Lock l;
    if (core) for (auto &c : core->node.carry) if (c.id == id && c.n) {
        size = c.size;
        for (int i = 0; i < c.n; ++i) out.insert(out.end(), c.hash[i], c.hash[i] + c.size);
    }
    return out;
}
void setFix(double lat, double lon) {
    if (!(fabs(lat) <= 90 && fabs(lon) <= 180) || (lat == 0 && lon == 0)) return;
    Lock l;
    fixLat = lround(lat * 1e6); fixLon = lround(lon * 1e6); fixTime = localNow();
}
bool position(int32_t &lat, int32_t &lon, uint32_t &when) {
    Lock l;
    if (fixTime) { lat = fixLat; lon = fixLon; when = fixTime; return true; }
    if (!core || !(core->node.app.lat || core->node.app.lon)) return false;
    lat = core->node.app.lat; lon = core->node.app.lon; when = 0;
    return true;
}
void testPackets() {
    static const uint8_t a[] = {0x10, 0x59, 0x0D, 0, 0, 0x43, 0x7D, 0x04, 0xFB, 0x30, 0x00, 0x01, 1, 2, 3}, b[] = {0x15, 0x02, 0xFB, 0x7D, 9, 9}, c[] = {0x0E, 0x00, 1, 2, 3, 4};
    Lock l;
    if (!core) return;
    core->node.note(a, sizeof a, -98, 4); core->node.note(b, sizeof b, -117, -7); core->node.note(c, sizeof c, -61, 11);
}

// ---- simulation: the whole client runs as always, but its packets go over USB to repeaters on the PC and back.
// Real data is saved before; the end throws the module away and loads it again. Ausfall: PC silent for 3 minutes
// or restart -> back to the real radio.
static std::atomic<uint32_t> simSeen{0};
static std::atomic<bool> simWatch{false};
bool simulating() { Lock l; return core && core->radio.sim(); }
uint32_t simulatedTx() { Lock l; return core ? core->radio.nSim : 0; }
static const char *simStop() {
    if (!simulating()) return nullptr;
    stop();
    const char *e = start(true);
    Serial.printf("[Sim] aus, Funk wieder echt: %s\n", e ? e : "ok");
    return e;
}
static void simGuard(void *) {
    while (simulating() && millis() - simSeen < 180000) vTaskDelay(pdMS_TO_TICKS(500));
    simStop();
    simWatch = false;
    vTaskDelete(nullptr);
}
const char *simulate(bool on) {
    if (!on) { simSeen = millis() - 180000; while (simWatch) delay(20); return core ? nullptr : "Funk startet nicht"; }
    if (simWatch) return nullptr;
    if (UltraPhone::state() == UltraPhone::Connected) return "Handy ist verbunden";
    {
        Lock l;
        if (!core) return "MeshCore l\xC3\xA4uft nicht";
        Node &n = core->node;
        if (n.pending || n.info.busy()) return "Es l\xC3\xA4uft noch etwas";
        if (n.contactsDirty) n.saveContacts();
        if (n.marks.dirty) n.saveMarks(kMarks);
        if (n.heardDirty) n.saveHeard(kHeardFile);
        if (!core->radio.simStart()) return "Sendet gerade";
        n.keep = false;
    }
    simSeen = millis();
    simWatch = true;
    if (xTaskCreatePinnedToCore(simGuard, "MeshSim", 8192, nullptr, 1, nullptr, 0) != pdPASS) { simWatch = false; simStop(); return "Speicher knapp"; }
    return nullptr;
}
bool probeArm(uint32_t ms) {      // true: keeps the radio lock until probeEnd(); 0 = only the lock
    xSemaphoreTakeRecursive(mutex(), portMAX_DELAY);
    if (!ms || (core && !parked && core->radio.probeArm(ms))) return true;
    if (core && !parked && !core->radio.sending()) core->radio.listen();
    xSemaphoreGiveRecursive(mutex());
    return false;
}
// L2: the CPU may sleep while the chip listens. A packet that ends meanwhile holds DIO1 high; its edge is lost.
bool nightLock() {
    xSemaphoreTakeRecursive(mutex(), portMAX_DELAY);
    if (!core || (!parked && core->radio.listening() && core->node.quiet())) return true;
    xSemaphoreGiveRecursive(mutex());
    return false;
}
void nightUnlock() {
    if (core && !parked && digitalRead(14) == HIGH) irq = true;
    xSemaphoreGiveRecursive(mutex());
}
void probeEnd(bool armed) { if (armed) core->radio.listen(); xSemaphoreGiveRecursive(mutex()); }
bool simulated(const char *hex, float snr, float rssi) {
    uint8_t b[255];
    const size_t n = strlen(hex);
    for (size_t i = 0; i < n; ++i) if (!isxdigit((unsigned char)hex[i])) return false;   // fromHex takes anything
    if (!n || n % 2 || n > 2 * sizeof b || !mesh::Utils::fromHex(b, n / 2, hex)) return false;
    simSeen = millis();
    Lock l;
    return core && core->radio.simPut(b, n / 2, snr, rssi);
}

// ---- USB "nav mesh:chats", and in the simulation only: demo, chattest, pin/mute/read:<row> ----
static void demoChats() {        // made-up groups, people and messages, RAM only
    addChannel("#schweiz", ""); addChannel("#bern", ""); newGroup("Familie Test");
    Lock l;
    Node &n = core->node;
    struct { const char *name; uint8_t type, fav; } who[] = {{"Anna", 1, 1}, {"Beat mit langem Namen 1234567", 1, 0}, {"Claudia \xF0\x9F\x98\x8A", 1, 0}, {"Raum Z\xC3\xBCrich", 3, 0}};
    uint8_t key[4][32];
    for (int i = 0; i < 4; ++i) {
        mesh::Utils::sha256(key[i], 32, (const uint8_t *)who[i].name, strlen(who[i].name));
        if (n.lookupContactByPubKey(key[i], 32)) continue;
        ContactInfo c{};
        memcpy(c.id.pub_key, key[i], 32);
        strlcpy(c.name, who[i].name, sizeof c.name);
        c.type = who[i].type; c.flags = who[i].fav; c.out_path_len = OUT_PATH_UNKNOWN; c.lastmod = utcNow() - i * 5000;
        n.addContact(c);
    }
    uint8_t swiss[8], fam[8];
    channelKey("#schweiz", swiss); channelKey("Familie Test", fam);
    auto put = [&](bool direct, const uint8_t *k, const char *from, const String &text, uint32_t ago, State s = Received) -> uint32_t {
        Msg &m = n.add(direct, k, from, text.c_str(), s, s != Received);
        m.time = localNow() - ago; m.hops = s == Received ? m.id % 4 : 0;
        return m.id;
    };
    const String me = "@[" + n.name + "] ";
    for (int i = 0; i < 30; ++i) put(false, swiss, i % 3 ? "HB9 Test" : "Mobile Stephane 68/70", "Nachricht " + String(i + 1) + (i % 5 ? "" : " mit etwas mehr Text, damit sie \xC3\xBC" "ber mehrere Zeilen geht"), 200000 - i * 6000);
    put(true, key[0], n.name.c_str(), "Angekommen?", 90000, Confirmed);
    put(true, key[0], "Anna", "Ja, alles gut", 89000);
    put(true, key[0], n.name.c_str(), "Diese kam nicht an", 88000, Failed);
    put(true, key[3], "Beat mit langem Namen 1234567", "Im Raum geschrieben", 4000);
    put(false, fam, "Anna", "Wann kommst du?", 3000);
    put(false, swiss, "HB9 Test", me + "h\xC3\xB6rst du mich?", 1200);
    const uint32_t own = put(false, fam, n.name.c_str(), "Um acht", 900, Sent);
    if (Msg *m = n.find(own)) m->repeats = 3;
    put(false, fam, "Anna", "Gut \xF0\x9F\x91\x8D", 600);
    put(true, key[1], "Beat mit langem Namen 1234567", "Hallo", 60);
    changed();
}
static void chatTest() {
    int bad = 0;
    auto check = [&](const char *what, bool ok) { Serial.printf("[ChatTest] %s %s\n", ok ? "OK    " : "FEHLER", what); bad += !ok; };
    auto row = [](const char *name) { for (auto &c : chats()) if (!strncmp(c.name, name, strlen(name))) return c; return Chat{}; };
    markAllRead();
    check("Alles gelesen", !unread());
    const size_t before = chats().size();
    demoChats();
    Chat a = row("Anna"), b = row("Beat"), s = row("#schweiz"), f = row("Familie"), z = row("Raum");
    check("Neue Chats in der Liste", chats().size() == before + 6);
    check("Favorit steht oben, danach der neueste", chats()[0].pinned && !strcmp(chats()[0].name, "Anna") && !strncmp(chats()[1].name, "Beat", 4));
    check("Schreiben gilt als gelesen", a.unread == 0 && a.count == 3 && f.unread == 1);
    check("Ungelesen und Erwaehnung je Gruppe", s.unread == 31 && s.mentions == 1 && s.firstUnread);
    check("Raum erkannt, Absender bleibt", z.room && z.direct && !strncmp(z.last.from, "Beat", 4));
    check("Oeffentlich lesbar", s.open && !f.open && f.removable);
    const unsigned all = unread();
    check("Summe", all == 31 + 1 + 1 + 1);
    check("Stumm: nur Erwaehnung zaehlt", setMuted(false, s.key, true) && unread() == all - 30 && row("#schweiz").muted);
    setMuted(false, s.key, false);
    check("Teilweise gelesen", markRead(false, s.key, s.firstUnread + 9) && row("#schweiz").unread == 21);
    check("Gelesen geht nie zurueck", markRead(false, s.key, s.firstUnread) && row("#schweiz").unread == 21);
    check("Gruppe angeheftet", setPinned(false, f.key, true) && row("Familie").pinned);
    check("Favorit weg", setPinned(true, a.key, false) && !row("Anna").pinned && !strncmp(chats()[0].name, "Familie", 7));
    check("Kontakte: 4 mehr, einer entfernt", removeContact(b.key) && !row("Beat").known && row("Beat").count == 1);
    {   // new people: the way of a received advert, after its signature was checked
        uint8_t pub[32], ad[8] = {0x81, 'D', 'o', 'r', 'a', 'X', 'Y', 'Z'};     // chat device with a name
        mesh::Utils::sha256(pub, 32, (const uint8_t *)"Dora", 4);
        const mesh::Identity id(pub);
        uint32_t when = utcNow();
        auto advert = [&] { Lock l; mesh::Packet p; p.header = ROUTE_TYPE_FLOOD | PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT; p.path_len = 0; p.payload_len = 0;
            core->node.onAdvertRecv(&p, id, ++when, ad, sizeof ad); };
        auto who = [&](bool &fresh) { for (auto &c : contacts()) if (!memcmp(c.peer.pub, pub, 32)) { fresh = c.fresh; return true; } return false; };
        auto text = [&] { Lock l; ContactInfo *c = core->node.lookupContactByPubKey(pub, 32); ContactInfo x{}; memcpy(x.id.pub_key, pub, 32); strcpy(x.name, "DoraXYZ");
            mesh::Packet p; p.header = ROUTE_TYPE_DIRECT; p.path_len = 0; p.payload_len = 0; core->node.incoming(c ? *c : x, &p, ++when, TXT_TYPE_PLAIN, nullptr, "Hallo"); };
        const size_t blocks = blocked().size();
        bool fresh = false, old = false;
        for (auto &c : contacts()) if (!memcmp(c.peer.key, a.key, 8)) old = !c.fresh;
        check("Vorhandene gelten als behalten", old);
        advert();
        check("Neue Person ist neu", who(fresh) && fresh);
        text();
        check("Chat mit neuer Person", row("Dora").fresh && row("Dora").unread == 1);
        check("Behalten", keepContact(pub) && who(fresh) && !fresh && !row("Dora").fresh);
        advert();
        check("Bleibt behalten", who(fresh) && !fresh);
        {
            Lock l;
            Node &x = core->node;
            auto says = [](bool done, const char *part) { return !done && strstr(failReason(), part); };
            const uint32_t was = x.pending;
            x.pending = 1;
            check("Grund: Nachricht unterwegs", says(blockContact(pub, true), "unterwegs") && says(removeContact(pub), "unterwegs") && says(clearChat(true, pub), "unterwegs"));
            x.pending = was;
            const PsVector<Blocked> list = x.blocks;
            x.blocks.resize(kBlockMax);
            check("Grund: Sperrliste voll", says(blockContact(pub, false), "voll"));
            x.blocks = list;
            check("Grund: nicht mehr da", says(unblock(pub), "vorhanden") && who(fresh) && row("Dora").count == 1 && blocked().size() == blocks);
        }
        check("Blockiert, Verlauf bleibt", blockContact(pub, false) && !who(fresh) && row("Dora").blocked && row("Dora").count == 1 && !row("Dora").unread && blocked().size() == blocks + 1);
        advert(); text();
        check("Kommt nicht zurueck", !who(fresh) && row("Dora").count == 1);
        {
            Lock l;
            Node &x = core->node;
            x.blockFile = "/mesh/test-b.bin";
            const bool ok = x.saveBlocks();
            x.blocks.clear(); x.loadBlocks();
            check("Datei: Sperrliste gleich", ok && x.blocks.size() == blocks + 1 && x.isBlocked(pub));
            File f = LittleFS.open(x.blockFile, "r+");
            const PsVector<Blocked> was = x.blocks;
            if (f) { f.seek(sizeof(Node::MarkHead) + 2); f.write((uint8_t)(pub[2] ^ 1)); f.close(); }
            x.loadBlocks();
            check("Datei: Sperrliste beschaedigt = leer", x.blocks.empty());
            x.blocks = was;
            LittleFS.remove(x.blockFile);
            x.blockFile = kBlocked;
        }
        check("Aufgehoben", unblock(pub) && who(fresh) && !fresh && blocked().size() == blocks && !unblock(pub));
        check("Blockiert mit Verlauf", blockContact(pub, true) && !row("Dora").count && unblock(pub));
        check("Entfernt kommt als neu zurueck", removeContact(pub) && (advert(), who(fresh)) && fresh);
        check("Schreiben behaelt", [&] { Lock l; core->node.add(true, pub, "Ich", "Hoi", Sent, true); return !core->node.marks.fresh(pub); }());
        clearChat(true, pub); removeContact(pub);
    }
    const String link = channelLink(f.key), mine = myLink();
    check("QR Gruppe", link.startsWith("meshcore://channel/add?name=Familie%20Test&secret=") && link.length() == 50 + 32);
    check("QR eigene Karte", mine.startsWith("meshcore://contact/add?name=") && mine.endsWith("&type=1"));
    check("Verlauf geloescht, Gruppe bleibt", clearChat(false, s.key) && row("#schweiz").count == 0 && row("#schweiz").known);
    check("Gruppe verlassen", removeChannel(f.key) && !row("Familie").known && unread() == 2);
    {
        Lock l;
        for (int i = 0; i < 600; ++i) core->node.add(false, s.key, "Viel", "Text", Received, false);
        const size_t n = core->node.msgs.size();
        check("Volle Gruppe verdraengt private Chats nicht", n == kKeep && row("Anna").count == 3 && row("Beat").count == 1);
        // files: the same functions as for the real ones, in their own files
        Node &x = core->node;
        x.keep = true; x.msgFile = "/mesh/test-n.bin";
        bool ok = x.rewriteMsgs();
        for (int i = 0; i < 5; ++i) x.store(x.add(true, a.key, "Anna", "Neu", Received, false), true);
        Msg &m = *x.find(x.nextId - 3);
        strcpy(m.text, "Geaendert"); x.store(m, false);
        const uint32_t next = x.nextId, id = m.id, base = x.marks.read(false, s.key);
        const PsVector<Msg> was = x.msgs;
        x.saveMarks("/mesh/test-c.bin");
        const size_t marks = x.marks.list.size();
        const uint32_t t0 = millis();
        x.loadMsgs(); x.loadMarks("/mesh/test-c.bin");
        const uint32_t took = millis() - t0;
        check("Datei: gleich wieder geladen", ok && x.nextId == next && x.msgs.size() == was.size() && !memcmp(x.msgs.data(), was.data(), was.size() * sizeof(Msg)));
        check("Datei: Zustand mitten in der Datei geaendert", x.find(id) && !strcmp(x.find(id)->text, "Geaendert"));
        check("Datei: Chat-Angaben gleich", x.marks.list.size() == marks && x.marks.read(false, s.key) == base);
        File f = LittleFS.open("/mesh/test-c.bin", "r+");
        if (f) { f.seek(sizeof(Node::MarkHead) + 2); f.write((uint8_t)'?'); f.close(); }
        x.loadMarks("/mesh/test-c.bin");
        check("Datei: beschaedigt = alles gelesen", x.marks.list.empty() && x.marks.base == next - 1);
        x.keep = false; x.msgFile = kMsgs;
        LittleFS.remove("/mesh/test-n.bin"); LittleFS.remove("/mesh/test-c.bin");
        Serial.printf("[ChatTest] Laden %lu ms\n", (unsigned long)took);
    }
    const uint32_t t = micros();
    const size_t n = chats().size();
    Serial.printf("[ChatTest] chats() mit %u Zeilen: %lu us\n", (unsigned)n, (unsigned long)(micros() - t));
    Serial.printf("[ChatTest] Ende, %d Fehler\n", bad);
}
bool usb(const String &what) {
    const bool list = what == "chats", demo = what == "demo:chats", test = what == "chattest";
    const int colon = what.indexOf(':');
    const String verb = colon > 0 ? what.substring(0, colon) : String();
    const bool act = verb == "pin" || verb == "mute" || verb == "read";
    if (!list && !demo && !test && !act) return false;
    if (!list && !simulating()) { Serial.println("[Chat] nur in der Simulation"); return true; }
    simSeen = millis();
    if (test) { chatTest(); return true; }
    if (demo) demoChats();
    auto rows = chats();
    if (act) {
        const size_t i = what.substring(colon + 1).toInt();
        if (i < rows.size()) {
            const Chat &c = rows[i];
            if (verb == "pin") setPinned(c.direct, c.key, !c.pinned);
            else if (verb == "mute") setMuted(c.direct, c.key, !c.muted);
            else markRead(c.direct, c.key);
        }
        rows = chats();
    }
    Serial.printf("[Chat] %u Chats, %u Kontakte, neu %u\n", (unsigned)rows.size(), (unsigned)contacts().size(), unread());
    for (auto &c : rows) Serial.printf("[Chat] %s neu=%u erwaehnt=%u anzahl=%u angeheftet=%d stumm=%d bekannt=%d %s\n", c.room ? "Raum" : c.direct ? "Privat" : c.open ? "Offen" : "Gruppe",
                                       c.unread, c.mentions, c.count, c.pinned, c.muted, c.known, c.name);
    return true;
}

// ---- self test: two complete nodes in memory, joined by a wire instead of radio ----
struct Wire2 { PsVector<uint8_t> toA, toB; };
class Loop : public mesh::Radio {
public:
    PsVector<uint8_t> *in = nullptr, *out = nullptr;
    int lose = 0;                // drops the next packets
    explicit Loop(int &) {}
    int recvRaw(uint8_t *b, int size) override {
        const int n = min<int>(in->size(), size);
        if (n) { memcpy(b, in->data(), n); in->clear(); }
        return n;
    }
    uint32_t getEstAirtimeFor(int) override { return 5; }
    float packetScore(float, int) override { return 1; }
    bool startSendRaw(const uint8_t *b, int n) override { if (lose > 0) --lose; else out->assign(b, b + n); return true; }
    bool isSendComplete() override { return true; }
    void onSendFinished() override {}
    bool isInRecvMode() const override { return true; }
};
static void testTask(void *arg) {
    int none = 0, bad = 0;
    auto check = [&](const char *what, bool ok) { Serial.printf("[MeshTest] %s %s\n", ok ? "OK    " : "FEHLER", what); bad += !ok; };
    uint8_t k[16];
    static const uint8_t want[16] = {0x9c, 0xd8, 0xfc, 0xf2, 0x2a, 0x47, 0x33, 0x3b, 0x59, 0x1d, 0x96, 0xa2, 0xb8, 0x48, 0xb7, 0x3f};
    mesh::Utils::sha256(k, 16, (const uint8_t *)"#test", 5);
    check("Kanalschluessel #test wie in der MeshCore-Doku", !memcmp(k, want, 16));
    Wire2 wire;
    auto *a = Core<Loop>::make(none, false), *b = Core<Loop>::make(none, false);
    if (a && b) {
        a->radio.in = &wire.toA; a->radio.out = &wire.toB; b->radio.in = &wire.toB; b->radio.out = &wire.toA;
        a->node.self_id = mesh::LocalIdentity(&a->rng); b->node.self_id = mesh::LocalIdentity(&b->rng);
        a->node.name = "Anna"; b->node.name = "Beat";
        a->node.addChannel("Test", kPublicKey); b->node.addChannel("Test", kPublicKey);
        a->node.begin(); b->node.begin();
        auto spin = [&](uint32_t ms, const std::function<bool()> &ok) {
            for (const uint32_t t = millis(); millis() - t < ms;) {
                a->node.loop(); a->node.pump(); b->node.loop(); b->node.pump();
                if (ok()) return true;
                delay(1);
            }
            return ok();
        };
        {
            mesh::Packet t;
            t.header = PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT;
            memcpy(t.payload, "Liri", 4); t.payload_len = 4;
            check("Region ch: Kennzahl wie unabhaengig gerechnet", Node::regionCode(&t) == 0x0D59);
        }
        mesh::Packet *hello = a->node.createSelfAdvert("Anna");
        a->node.floodCh(hello);
        check("Region ch und 2-Byte-Pfad gesetzt", hello->getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD && hello->getPathHashSize() == 2 &&
              hello->transport_codes[0] == Node::regionCode(hello));
        check("Vorstellung A an B (Signatur geprueft)", spin(3000, [&] { return b->node.getNumContacts() == 1; }));
        {
            Node &n = b->node;
            const Packet &p = n.log[1];
            check("Paketliste: Vorstellung direkt gehoert", n.logNext == 2 && n.counts[4] == 1 && p.type == 4 && !p.direct && !p.hops && p.hashSize == 2);
            check("Geraet gemerkt", n.heard.size() == 1 && !strcmp(n.heard[0].name, "Anna") && n.heardDirty);
            const char *path = "/mesh/selbsttest.bin";
            if (!LittleFS.exists(kDir)) LittleFS.mkdir(kDir);
            const Peer was = n.heard.empty() ? Peer{} : n.heard[0];
            n.saveHeard(path); n.saveHeard(path);
            n.heard.clear(); n.loadHeard(path);
            check("Geraeteliste gespeichert und gleich geladen", n.heard.size() == 1 && !memcmp(&n.heard[0], &was, sizeof was));
            File f = LittleFS.open(path, "r+");
            if (f) { f.seek(sizeof(Node::HeardHead) + 9); f.write((uint8_t)'?'); f.close(); }
            n.heard.clear(); n.loadHeard(path);
            check("Beschaedigte Geraeteliste abgelehnt", n.heard.empty());
            LittleFS.remove(path);
            n.heard.push_back(was);
            const uint8_t none[] = {0xFB, 0x30};
            check("Leere Relais-Tabelle: kein Treffer", relay(none, 2).count == 0);
        }
        b->node.floodCh(b->node.createSelfAdvert("Beat"));
        check("Vorstellung B an A", spin(3000, [&] { return a->node.getNumContacts() == 1; }));
        {
            Node &n = a->node;
            uint8_t r[38] = {0x92, (uint8_t)-26};     // Beat plays a repeater that hears Anna with -6.5 dB
            n.seek();
            spin(300, [] { return false; });
            memcpy(r + 6, b->node.self_id.pub_key, 32);
            b->node.sendZeroHop(b->node.createControlData(r, sizeof r));      // wrong number: not an answer to us
            spin(300, [] { return false; });
            check("Suche: fremde Antwort ignoriert", n.near1.empty());
            memcpy(r + 2, &n.seekTag, 4);
            b->node.sendZeroHop(b->node.createControlData(r, sizeof r));
            check("Suche: Repeater hoert uns mit -6,5 dB", spin(2000, [&] { return n.near1.size() == 1; }) && n.near1[0].snrOut == -6.5f && !memcmp(n.near1[0].pub, r + 6, 32));
            ContactInfo *c = n.lookupContactByPubKey(b->node.self_id.pub_key, 32);
            const bool begun = c && n.askStart(b->node.self_id.pub_key, true) && n.info.step == RepeaterInfo::Login;
            check("Abfrage: Anmeldung als Gast", begun);
            if (begun) {
                uint8_t d[4 + 60] = {1, 2, 3, 4, 0, 0, 0, 1};
                n.onContactResponse(*c, d, 17);
                check("Abfrage: wartet auf den Rueckweg", n.askDue != 0);
                n.askDue = millis(); n.askTick();
                check("Abfrage: Status angefragt", n.info.step == RepeaterInfo::Status);
                const uint16_t mv = 4123; const int16_t nf = -112; const uint32_t v[4] = {1000, 200, 60, 90061};
                memset(d, 0, sizeof d); d[0] = 9;
                n.onContactResponse(*c, d, sizeof d);
                check("Abfrage: falsche Nummer ignoriert", n.info.step == RepeaterInfo::Status);
                memcpy(d, &n.askTag, 4); memcpy(d + 4, &mv, 2); memcpy(d + 8, &nf, 2); memcpy(d + 12, v, 16);
                n.onContactResponse(*c, d, sizeof d);
                check("Abfrage: Status gelesen", n.info.step == RepeaterInfo::Neighbours && n.info.milliVolt == 4123 && n.info.noise == -112 &&
                      n.info.received == 1000 && n.info.sent == 200 && n.info.airSeconds == 60 && n.info.upSeconds == 90061);
                const uint8_t nb[] = {20, 0, 2, 0, 0xFB, 0x30, 0xD8, 0xF0, 60, 0, 0, 0, 22, 1, 2, 3, 4, 0, 1, 0, 0, (uint8_t)-10};
                memcpy(d, &n.askTag, 4); memcpy(d + 4, nb, sizeof nb);
                n.onContactResponse(*c, d, 4 + sizeof nb);
                check("Abfrage: Nachbarn gelesen", n.info.step == RepeaterInfo::Done && n.info.neighbours == 20 && n.info.list.size() == 2 &&
                      n.info.list[0].snr == 5.5f && n.info.list[1].ago == 256 && n.info.list[1].snr == -2.5f);
                n.askStart(b->node.self_id.pub_key, true);
                n.askUntil = millis() - 1;
                n.askTick();
                check("Abfrage: keine Antwort, kein zweiter Versuch", n.info.step == RepeaterInfo::Silent);
            }
            mesh::Packet t;
            t.header = PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT | ROUTE_TYPE_FLOOD;
            memcpy(t.payload, "Echo", 4); t.payload_len = 4;
            const uint8_t way[] = {0xFB, 0x30, 0x7D, 0x04, 0xFB, 0x30};
            memcpy(t.path, way, 6); t.path_len = 1 << 6 | 3;
            n.noteCarriers(7, &t);
            t.path[0] = 0xAA; n.noteCarriers(7, &t);
            check("Weg der eigenen Nachricht: 3 Relais, keines doppelt", n.carry[0].id == 7 && n.carry[0].n == 3 && n.carry[0].size == 2 && n.carry[0].hash[2][0] == 0xAA);
            spin(1500, [] { return false; });          // let the test packets leave the queue
        }
        a->node.say(0, "Gr\xC3\xBCezi Kanal");
        check("Kanalnachricht A an B", spin(3000, [&] { return b->node.msgs.size() == 1; }) && !strcmp(b->node.msgs[0].text, "Gr\xC3\xBCezi Kanal") &&
              !strcmp(b->node.msgs[0].from, "Anna"));
        const uint32_t id = a->node.add(true, b->node.self_id.pub_key, "Anna", "Privat \xC3\xA4\xC3\xB6\xC3\xBC", Queued, true).id;
        check("Privat A an B, bestaetigt", spin(6000, [&] { return a->node.find(id)->state == Confirmed; }) && b->node.msgs.size() == 2 &&
              !strcmp(b->node.msgs[1].text, "Privat \xC3\xA4\xC3\xB6\xC3\xBC"));
        a->radio.lose = 1;
        const uint32_t id2 = a->node.add(true, b->node.self_id.pub_key, "Anna", "Zweiter Versuch", Queued, true).id;
        check("Paket verloren, Wiederholung klappt", spin(9000, [&] { return a->node.find(id2)->state == Confirmed; }) && b->node.msgs.size() == 3);
        a->radio.lose = 99;
        const uint32_t id3 = a->node.add(true, b->node.self_id.pub_key, "Anna", "Niemand da", Queued, true).id;
        check("Niemand antwortet: nicht bestaetigt", spin(15000, [&] { return a->node.find(id3)->state == Failed; }));
        // the phone protocol, without Bluetooth: Beat is operated by an app
        a->radio.lose = 0;
        PsVector<PsVector<uint8_t>> got;
        b->node.tap = [&](const uint8_t *d, size_t n) { got.emplace_back(d, d + n); };
        auto ask = [&](std::initializer_list<uint8_t> h, const char *text = "") {
            uint8_t f[UltraPhone::kFrame + 1] = {};
            size_t n = std::copy(h.begin(), h.end(), f) - f;
            const size_t t = strlen(text);
            memcpy(f + n, text, t);
            got.clear();
            b->node.appCommand(f, n + t);
            return !got.empty();
        };
        auto first = [&](uint8_t code, size_t n) { return !got.empty() && got[0][0] == code && got[0].size() == n; };
        check("App: Geraeteabfrage", ask({22, 14}) && first(13, 82));
        check("App: Start, eigene Kennung", ask({1, 0, 0, 0, 0, 0, 0, 0}, "Test") && first(5, 58 + 4) && !memcmp(got[0].data() + 4, b->node.self_id.pub_key, 32));
        ask({4});
        const bool begin = first(2, 5);
        b->node.appList();
        check("App: Kontakte", begin && got.size() == 3 && got[1][0] == 3 && got[1].size() == 148 && !memcmp(got[1].data() + 1, a->node.self_id.pub_key, 32) && got[2][0] == 4);
        check("App: Kanal 0", ask({31, 0}) && first(18, 50) && !strcmp((char *)got[0].data() + 2, "Test"));
        check("App: Unbekannter Befehl", ask({200}) && first(1, 2));
        check("App: Schluessel bleibt auf der Uhr", ask({23}) && first(15, 1));
        const uint8_t *k6 = a->node.self_id.pub_key;
        const size_t before = a->node.msgs.size();
        check("App: Text abgeschickt", ask({2, 0, 0, 1, 2, 3, 4, k6[0], k6[1], k6[2], k6[3], k6[4], k6[5]}, "Vom Handy") && first(6, 10));
        check("App: Bestaetigung kommt an", spin(6000, [&] { for (auto &g : got) if (g[0] == 0x82) return true; return false; }) &&
              a->node.msgs.size() == before + 1 && !strcmp(a->node.msgs.back().text, "Vom Handy") && b->node.msgs.back().state == Confirmed);
        ask({10});
        while (first(16, got[0].size())) ask({10});   // older messages
        got.clear();
        a->node.add(true, b->node.self_id.pub_key, "Anna", "Ans Handy", Queued, true);
        const bool told = spin(6000, [&] { for (auto &g : got) if (g[0] == 0x83) return true; return false; });
        ask({10});
        check("App: Nachricht abgeholt", told && first(16, 16 + 9) && !memcmp(got[0].data() + 16, "Ans Handy", 9));
        check("App: keine weitere", ask({10}) && first(10, 1));
        b->node.tap = nullptr;
    } else check("Speicher", false);
    Core<Loop>::drop(a); Core<Loop>::drop(b);
    Serial.printf("[MeshTest] Ende, %d Fehler, Stapel frei %u\n", bad, (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    *static_cast<volatile bool *>(arg) = true;
    vTaskDelete(nullptr);
}
void selfTest() {
    volatile bool ready = false;
    if (xTaskCreatePinnedToCore(testTask, "MeshTest", 10240, (void *)&ready, 2, nullptr, 0) != pdPASS) { Serial.println("[MeshTest] kein Speicher"); return; }
    while (!ready) delay(20);
}
} // namespace UltraMC
#endif
