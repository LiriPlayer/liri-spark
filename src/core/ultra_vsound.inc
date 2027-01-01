// Sound of the video player (25.12.2026, video V2): 16 bit PCM track of the AVI -> MAX98357A.
// The file is read by the player's reader only (fill()), a ring in PSRAM holds ~1.5 s, a small task
// moves it to the I2S DMA. The number of samples played is the clock the pictures follow.
// Ausfall: no I2S channel, no memory or no PCM track -> open() false, the video plays silent;
// ring runs empty -> silence, the clock stops until data is back (picture waits with it).
// Included by ultra_video.inc.
// Above 100 % the limiter of ultra_loud.h makes quiet films louder without clipping.
#include <driver/i2s_std.h>
#include "ultra_loud.h"

namespace UltraVSound {
constexpr int kBlock = 240, kDescs = 4;  // DMA: 4 x 240 frames
struct State {
    i2s_chan_handle_t tx = nullptr;
    TaskHandle_t task = nullptr, owner = nullptr;
    uint8_t *ring = nullptr;
    uint32_t cap = 0;                    // power of two
    volatile uint32_t wr = 0, rd = 0;    // running byte counts
    uint32_t next = 0, skip = 0;         // reader: next chunk, bytes of it already used
    volatile uint32_t startFrame = 0, played = 0;
    volatile bool run = false, idle = true, quit = false, ended = false, starved = false;
    volatile int volume = 60;            // 0..UltraLoud::kMax, 100 = as recorded
    volatile bool mute = false;
    uint32_t gaps = 0;
    int fb = 2;                          // bytes per frame in the file
};
State a;
inline bool active() { return a.tx != nullptr; }
inline int16_t at(uint32_t byte) { const uint8_t *p = a.ring + (byte & (a.cap - 1)); return (int16_t)(p[0] | p[1] << 8); }
int peakOf(uint32_t from, int frames) {
    int m = 0;
    for (uint32_t i = 0, n = (uint32_t)frames * (a.fb / 2); i < n; ++i) { const int v = abs((int)at(from + i * 2)); if (v > m) m = v; }
    return m;
}
void taskMain(void *) {
    int16_t out[kBlock * 2];
    float gain = 0; // moves to the wanted volume within one block (11 ms): no clicks on pause, mute and seek
    UltraLoud::Limiter lim;
    for (;;) {
        if (a.quit) break;
        if (!a.run) { a.idle = true; gain = 0; lim.reset(); ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)); continue; }
        a.idle = false;
        if (a.wr - a.rd > a.cap) a.rd = a.wr; // seek() met this block half way
        const uint32_t have = (a.wr - a.rd) / a.fb;
        const int n = (int)min<uint32_t>(have, kBlock);
        if (!n) {
            if (!a.ended && !a.starved) { a.starved = true; a.gaps++; }
            memset(out, 0, sizeof(out));
        } else a.starved = false;
        if (n) {
            const float want = a.mute ? 0.f : UltraLoud::gainOf(a.volume), was = gain, top = max(want, was);
            float from = 1, to = 1;
            if (top > 1) lim.block(peakOf(a.rd, n), peakOf(a.rd + n * a.fb, (int)min<uint32_t>(have - n, kBlock)), top, from, to);
            else lim.reset();
            for (int i = 0; i < n; ++i) {
                const float k = (float)i / n, g = (was + (want - was) * k) * (from + (to - from) * k);
                const int16_t l = at(a.rd + i * a.fb), r = a.fb == 4 ? at(a.rd + i * a.fb + 2) : l;
                out[i * 2] = UltraLoud::clip(l * g);
                out[i * 2 + 1] = UltraLoud::clip(r * g);
            }
            gain = want;
        }
        size_t w = 0;
        i2s_channel_write(a.tx, out, (n ? n : kBlock) * 4, &w, pdMS_TO_TICKS(200));
        if (n) { a.rd = a.rd + n * a.fb; a.played = a.played + n; }
    }
    xTaskNotifyGive(a.owner);
    vTaskDelete(nullptr);
}
void close() {
    if (a.task) {
        a.quit = true; a.owner = xTaskGetCurrentTaskHandle();
        xTaskNotifyGive(a.task);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        a.task = nullptr;
    }
    if (a.tx) { i2s_channel_disable(a.tx); i2s_del_channel(a.tx); a.tx = nullptr; }
    if (a.ring) { heap_caps_free(a.ring); a.ring = nullptr; }
}
bool open(const UltraAvi::Avi &v) {
    const int vol = a.volume; const bool mute = a.mute; // kept between videos
    a = State{};
    a.volume = vol; a.mute = mute;
    if (!v.ch || !v.chunks) return false;
    a.fb = v.ch * 2;
    a.cap = v.rate * a.fb > 60000 ? 262144 : 65536;
    a.ring = (uint8_t *)heap_caps_malloc(a.cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!a.ring) return false;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    cc.dma_desc_num = kDescs; cc.dma_frame_num = kBlock; cc.auto_clear = true;
    if (i2s_new_channel(&cc, &a.tx, nullptr) != ESP_OK) { a.tx = nullptr; close(); return false; }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(v.rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = bruceConfigPins.speaker_bus.bclk, .ws = bruceConfigPins.speaker_bus.ws,
                     .dout = bruceConfigPins.speaker_bus.dout, .din = I2S_GPIO_UNUSED, .invert_flags = {false, false, false}},
    };
    if (i2s_channel_init_std_mode(a.tx, &sc) != ESP_OK || i2s_channel_enable(a.tx) != ESP_OK ||
        xTaskCreatePinnedToCore(taskMain, "vsound", 3072, nullptr, 7, &a.task, 0) != pdPASS) {
        a.task = nullptr;
        i2s_del_channel(a.tx); a.tx = nullptr; close();
        return false;
    }
    return true;
}
// stop and forget what is buffered; the reader goes on at `ms` (caller: nobody is inside fill())
void seek(const UltraAvi::Avi &v, uint32_t ms) {
    if (!active()) return;
    a.run = false;
    for (int i = 0; i < 100 && !a.idle; ++i) delay(2);
    const uint32_t frame = (uint32_t)((uint64_t)ms * v.rate / 1000), at = frame * a.fb;
    uint32_t lo = 0, hi = v.chunks; // first chunk that ends behind `at`
    while (lo < hi) { const uint32_t m = (lo + hi) / 2; if (v.aEnd[m] > at) hi = m; else lo = m + 1; }
    a.next = lo;
    a.skip = lo < v.chunks ? at - (lo ? v.aEnd[lo - 1] : 0) : 0;
    a.wr = a.rd = 0; a.played = 0; a.startFrame = frame; a.starved = false;
    a.ended = lo >= v.chunks;
}
// read more of the track; at most `budget` bytes per call so a frame is never late because of it
template <class R> void fill(R &f, const UltraAvi::Avi &v, uint32_t budget) {
    if (!active()) return;
    while (budget && a.next < v.chunks) {
        const uint32_t len = v.aEnd[a.next] - (a.next ? v.aEnd[a.next - 1] : 0);
        const uint32_t room = a.cap - (a.wr - a.rd), pos = a.wr & (a.cap - 1);
        uint32_t n = min(min(len - a.skip, room), min(a.cap - pos, budget));
        n -= n % a.fb;
        if (!n) { if (len - a.skip < (uint32_t)a.fb) { a.next++; a.skip = 0; continue; } break; }
        if (room < 2048 && n < len - a.skip) break; // nearly full: no tiny reads
        if (!f.read(v.aOff[a.next] + a.skip, a.ring + pos, n)) { a.next = v.chunks; break; }
        a.wr = a.wr + n; a.skip += n; budget -= n;
        if (a.skip >= len) { a.next++; a.skip = 0; }
    }
    if (a.next >= v.chunks) a.ended = true;
}
inline uint32_t buffered() { return a.wr - a.rd; }
void play(bool on) { if (active() && a.run != on) { a.run = on; if (on) xTaskNotifyGive(a.task); } }
// position of the sound in ms, false = no clock (silent file, track over, not started yet)
bool clock(const UltraAvi::Avi &v, uint32_t &ms) {
    if (!active() || !a.run || (a.ended && a.wr == a.rd)) return false;
    const uint32_t queued = kBlock * kDescs, p = a.played;
    if (p < queued) return false; // DMA still filling
    ms = (uint32_t)((uint64_t)(a.startFrame + p - queued) * 1000 / v.rate);
    return true;
}
} // namespace UltraVSound
