#if __has_include(<ultra_ui.h>)
#include "ultra_csi.h"
#include "core/radio_mem.h"
#include "core/wifi/wifi_common.h"
#include <WiFi.h>
#include <atomic>
#include <esp_wifi.h>
#include <functional>
#include <math.h>
namespace UltraCsi {
static Source *sources = nullptr;
static std::atomic<int> many{0};
static Sample *ring = nullptr;
constexpr uint32_t ringSize = 512;                    // ~70 KB PSRAM, over 1 s at 400 packets/s
static std::atomic<uint32_t> head{0}, tail{0};
static volatile uint32_t dropped = 0;
static volatile bool on = false;
static uint8_t own[6];
static bool rateOk = false;

static int find(const uint8_t *mac) {
    const int n = many.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) if (!memcmp(sources[i].mac, mac, 6)) return i;
    return -1;
}
// Both callbacks run in the WLAN task: count and copy only.
static void packet(void *buf, wifi_promiscuous_pkt_type_t type) {
    if (!on || type != WIFI_PKT_MGMT) return;
    const auto *p = static_cast<const wifi_promiscuous_pkt_t *>(buf);
    const uint8_t *d = p->payload;
    const int len = int(p->rx_ctrl.sig_len) - 4;
    if (len < 38 || (d[0] != 0x80 && d[0] != 0x50)) return;       // beacon, probe response
    int i = find(d + 10);
    if (i < 0) {
        const int n = many.load(std::memory_order_relaxed);
        if (n >= maxSources) return;
        Source &s = sources[n];
        memset(&s, 0, sizeof s);
        memcpy(s.mac, d + 10, 6);
        s.channel = p->rx_ctrl.channel;
        for (int k = 36; k + 2 <= len && k + 2 + d[k + 1] <= len; k += 2 + d[k + 1]) {
            if (d[k] == 0 && d[k + 1] <= 32) memcpy(s.name, d + k + 2, d[k + 1]);
            if (d[k] == 3 && d[k + 1] == 1) s.channel = d[k + 2];
        }
        many.store(n + 1, std::memory_order_release);
        i = n;
    }
    Source &s = sources[i];
    s.rssi = p->rx_ctrl.rssi;
    if (d[0] == 0x80) s.beacons = s.beacons + 1; else s.answers = s.answers + 1;
    if (p->rx_ctrl.sig_mode || p->rx_ctrl.rate >= 8) s.ofdm = s.ofdm + 1;   // rate 0-7 = 1 … 11 Mbit/s
}
static void state(void *, wifi_csi_info_t *c) {
    if (!on || !c || !c->buf) return;
    const int i = find(c->mac);
    if (i < 0) return;
    sources[i].csi = sources[i].csi + 1;
    const uint32_t h = head.load(std::memory_order_relaxed);
    if (h - tail.load(std::memory_order_acquire) >= ringSize) { dropped = dropped + 1; return; }
    Sample &s = ring[h % ringSize];
    s.us = c->rx_ctrl.timestamp; s.source = uint8_t(i); s.rssi = c->rx_ctrl.rssi;
    s.len = uint8_t(c->len < 128 ? c->len : 128);
    memcpy(s.iq, c->buf, s.len);
    if (c->first_word_invalid) memset(s.iq, 0, 4);
    head.store(h + 1, std::memory_order_release);
}
const char *start() {
    if (on) return nullptr;
    if (WiFi.isConnected() || WiFi.getMode() != WIFI_MODE_NULL) return "WLAN ist in Gebrauch";
    if (!radioHasMemForWifi(false)) return "Speicher knapp";
    if (!sources) sources = static_cast<Source *>(heap_caps_calloc(maxSources, sizeof(Source), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!ring) ring = static_cast<Sample *>(heap_caps_malloc(ringSize * sizeof(Sample), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!sources || !ring) return "Speicher knapp";
    many = 0; head = 0; tail = 0; dropped = 0;
    if (!WiFi.mode(WIFI_MODE_STA)) return "WLAN startet nicht";
    // The rate can only be set between init and start. 1 Mbit/s (default) would bring answers without CSI.
    esp_wifi_stop();
    wifi_tx_rate_config_t rate = {};
    rate.phymode = WIFI_PHY_MODE_11G; rate.rate = WIFI_PHY_RATE_6M;
    const esp_err_t r = esp_wifi_config_80211_tx(WIFI_IF_STA, &rate);
    rateOk = r == ESP_OK;
    esp_err_t e = esp_wifi_start();
    esp_wifi_set_country_code("CH", true);
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_get_mac(WIFI_IF_STA, own);
    wifi_promiscuous_filter_t f = {WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA};
    esp_wifi_set_promiscuous_filter(&f);
    esp_wifi_set_promiscuous_rx_cb(packet);
    if (!e) e = esp_wifi_set_promiscuous(true);
    wifi_csi_config_t c = {};
    c.lltf_en = true; c.ltf_merge_en = true;              // the same 52 carriers for every kind of packet
    if (!e) e = esp_wifi_set_csi_config(&c);
    if (!e) e = esp_wifi_set_csi_rx_cb(state, nullptr);
    if (!e) e = esp_wifi_set_csi(true);
    Serial.printf("[Csi] start err=%d rate=%d\n", int(e), int(r));
    on = true;
    if (e) { stop(); return "WLAN-Messung geht nicht"; }
    return nullptr;
}
void stop() {
    if (!on) return;
    on = false;
    esp_wifi_set_csi(false);
    esp_wifi_set_csi_rx_cb(nullptr, nullptr);
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    wifiDisconnect();
    free(sources); sources = nullptr; many = 0;
    free(ring); ring = nullptr;
}
bool running() { return on; }
bool tune(int channel) { return on && esp_wifi_set_channel(uint8_t(channel), WIFI_SECOND_CHAN_NONE) == ESP_OK; }
bool call() {
    if (!on) return false;
    uint8_t f[] = {0x40, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0, 0,
                   0, 0,                                          // any name
                   1, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c};   // 6* 9 12* 18 24* 36 48 54: no 802.11b
    memcpy(f + 10, own, 6);
    return esp_wifi_80211_tx(WIFI_IF_STA, f, sizeof f, true) == ESP_OK;
}
int count() { return many.load(std::memory_order_acquire); }
const Source &source(int i) { return sources[i]; }
bool next(Sample &s) {
    const uint32_t t = tail.load(std::memory_order_relaxed);
    if (!ring || t == head.load(std::memory_order_acquire)) return false;
    s = ring[t % ringSize];
    tail.store(t + 1, std::memory_order_release);
    return true;
}
uint32_t lost() { return dropped; }
void amplitudes(const Sample &s, uint8_t *out) {
    for (int k = 0; k < carriers; ++k) {
        const int i = k < 26 ? 38 + k : k - 25;                   // buffer: 0 … 31, -32 … -1
        const float a = s.iq[2 * i], b = s.iq[2 * i + 1];
        const float v = sqrtf(a * a + b * b);
        out[k] = uint8_t(v > 255 ? 255 : v + 0.5f);
    }
}
// ---- probe over USB: nav "csi:<seconds>[;ch=<1-13>][;hz=<calls/s>][;dump=1]" ----
static String want;
static volatile bool busy = false;
static long arg(const char *key, long def) { const int i = want.indexOf(key); return i < 0 ? def : want.substring(i + strlen(key)).toInt(); }
static void ram(const char *when) {
    Serial.printf("[Csi] ram %s free=%u block=%u psram=%u\n", when, unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                  unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)), unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}
static void probe(void *) {
    const int seconds = constrain(want.toInt(), 0, 600), hz = constrain(arg("hz=", 20), 1, 50);
    int ch = constrain(arg("ch=", 0), 0, 13);
    const bool dump = arg("dump=", 0) != 0;
    ram("before");
    const char *why = start();
    if (why) Serial.printf("[Csi] %s\n", why);
    else {
        ram("on");
        static Sample s;
        uint32_t calls = 0, sent = 0;
        auto run = [&](uint32_t ms, const std::function<void()> &tick) {
            const uint32_t from = millis();
            uint32_t next1 = from;
            while (millis() - from < ms) {
                if (int32_t(millis() - next1) >= 0) { next1 += 1000 / hz; ++calls; sent += call(); }
                tick();
                vTaskDelay(1);
            }
        };
        if (!ch) {
            for (int k = 1; k <= 13; ++k) {
                const bool ok = tune(k);
                run(600, [&]() { while (next(s)) {} });
                if (!ok) Serial.printf("[Csi] channel %d refused\n", k);
            }
            int best = 0;
            for (int k = 1; k <= 13; ++k) {
                int n = 0, good = 0;
                for (int i = 0; i < count(); ++i) if (source(i).channel == k) { ++n; good += source(i).csi > 0; }
                if (n) Serial.printf("[Csi] channel %d senders=%d withCsi=%d\n", k, n, good);
                if (good * 100 + n > best) { best = good * 100 + n; ch = k; }
            }
            for (int i = 0; i < count(); ++i) {
                const Source &q = source(i);
                Serial.printf("[Csi] sender %d ch=%u rssi=%d beacons=%lu answers=%lu ofdm=%lu csi=%lu\n", i, q.channel, int(q.rssi),
                              (unsigned long)q.beacons, (unsigned long)q.answers, (unsigned long)q.ofdm, (unsigned long)q.csi);
            }
            Serial.printf("[Csi] calls=%lu sent=%lu lost=%lu\n", (unsigned long)calls, (unsigned long)sent, (unsigned long)lost());
        }
        if (ch && seconds) {
            tune(ch);
            Serial.printf("[Csi] measure channel=%d seconds=%d hz=%d\n", ch, seconds, hz);
            static uint16_t per[maxSources];
            memset(per, 0, sizeof per);
            const uint32_t from = millis();
            uint32_t mark = from;
            run(seconds * 1000UL, [&]() {
                while (next(s)) {
                    ++per[s.source];
                    if (!dump) continue;
                    uint8_t a[carriers]; amplitudes(s, a);
                    char line[24 + 2 * carriers];
                    int n = snprintf(line, sizeof line, "C%02x%08lx%02x", s.source, (unsigned long)s.us, uint8_t(s.rssi));
                    unsigned sum = 0;
                    for (uint8_t v : a) { n += snprintf(line + n, sizeof line - n, "%02x", v); sum += v; }
                    snprintf(line + n, sizeof line - n, "%02x", sum & 255);
                    Serial.println(line);
                }
                if (millis() - mark >= 10000) {
                    mark = millis();
                    String t;
                    for (int i = 0; i < count(); ++i) if (per[i]) { t += " " + String(i) + ":" + String(per[i] / 10.0f, 1) + "/s@" + String(int(source(i).rssi)); per[i] = 0; }
                    Serial.printf("[Csi] t=%lus lost=%lu%s\n", (unsigned long)((mark - from) / 1000), (unsigned long)lost(), t.c_str());
                }
            });
        }
        stop();
        vTaskDelay(200);
        ram("after");
    }
    Serial.println("[Csi] end");
    busy = false;
    vTaskDelete(nullptr);
}
} // namespace UltraCsi
// 30.12.2026, measured on the StickS3 (same chip): once WLAN was switched off completely, the channel state is one
// fixed pattern until the next restart, whichever tool switched it off. The radio part loses its supply and with it
// settings only made at a cold start. One extra user keeps the supply on from the first WLAN start.
// Setting it up again instead (esp_phy_load_cal_and_init) gives real values, but only half of the packets.
extern "C" void esp_wifi_power_domain_on(void);
void ultraCsiKeep() {
    WiFi.onEvent([](arduino_event_id_t e, arduino_event_info_t) {
        static bool held = false;
        if (held || (e != ARDUINO_EVENT_WIFI_STA_START && e != ARDUINO_EVENT_WIFI_AP_START)) return;
        held = true;
        esp_wifi_power_domain_on();
        Serial.println("[Csi] radio supply held");
    });
}
void ultraCsiUsb(const String &s) {
    if (UltraCsi::busy || UltraCsi::running()) { Serial.println("[Csi] busy"); return; }
    UltraCsi::want = s;
    UltraCsi::busy = true;
    if (xTaskCreatePinnedToCore(UltraCsi::probe, "CsiProbe", 6144, nullptr, 1, nullptr, 1) != pdPASS) { UltraCsi::busy = false; Serial.println("[Csi] no task"); }
}
#endif
