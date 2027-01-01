// Movement recognition behind the D+ display (30.12.2026, PLAN Stufe 3). Rules: ultra_motion_core.h.
// A task of its own calls the routers and reads the packets, so drawing never costs measurements.
#include "ultra_csi.h"
#include "ultra_motion_core.h"
#include <mutex>
bool ultraMoveSensor(uint32_t &at);      // ultra_raise.inc
void ultraTiltLoad();
int ultraTiltOpen(int now, bool upside);
int ultraTiltSide(int now, bool upside);
void ultraTiltClose();
namespace UltraDp {
namespace Motion {
namespace Sense {
namespace Core = UltraMotionCore;
struct Slot {
    Core::Track track;
    int source; bool stick, online, active;
    uint32_t heard, hot;                 // millis: last packet, last time active (0 = never)
    int count, perSecond;
    float ratio;
};
struct State {
    std::mutex lock;                     // guards everything below; held for microseconds only
    Slot slot[20];
    int n, progress, channel;
    Phase phase;
    uint8_t history[60];
    int peak;                            // strongest value of the running second
    uint32_t last;                       // millis of the last movement, 0 = none yet
};
static State *st = nullptr;
static volatile bool quit = false, again = false, paused = false, ended = true;
static int slotOf(int source) { for (int i = 0; i < st->n; ++i) if (st->slot[i].source == source) return i; return -1; }
// One router often sends several names; its addresses differ only in the first and last byte.
static bool known(const uint8_t *mac) {
    for (int i = 0; i < st->n; ++i) if (!memcmp(UltraCsi::source(st->slot[i].source).mac + 1, mac + 1, 4)) return true;
    return false;
}
static bool isStick(const UltraCsi::Source &q) { return !strcmp(q.name, "Liri-Stick"); }
static void task(void *) {
    static UltraCsi::Sample s;
    static uint32_t before[UltraCsi::maxSources];
    uint32_t nextCall = millis();
    auto wait = [&]() {
        const uint32_t now = millis();
        if (int32_t(now - nextCall) >= 0) { nextCall = now + 50; UltraCsi::call(); }
        vTaskDelay(1);
    };
    auto mark = [&]() { for (int i = 0; i < UltraCsi::maxSources; ++i) before[i] = i < UltraCsi::count() ? UltraCsi::source(i).csi : 0; };
    while (!quit) {
        // ---- which channel: the stick wins, otherwise the one with most usable senders ----
        again = false;
        { std::lock_guard<std::mutex> g(st->lock); st->n = 0; st->progress = 0; st->channel = 0; st->last = 0; st->peak = 0;
          memset(st->history, 0, sizeof st->history); st->phase = Search; }
        mark();
        for (int ch = 1; ch <= 13 && !quit; ++ch) {
            UltraCsi::tune(ch);
            for (const uint32_t from = millis(); millis() - from < 600 && !quit;) { while (UltraCsi::next(s)) {} wait(); }
            std::lock_guard<std::mutex> g(st->lock);
            st->progress = ch * 100 / 13;
        }
        int score[14] = {}, channel = 0;
        for (int i = 0; i < UltraCsi::count(); ++i) {
            const auto &q = UltraCsi::source(i);
            if (q.channel >= 1 && q.channel <= 13 && q.csi > before[i] + 2) score[q.channel] += isStick(q) ? 1000 : 1;
        }
        for (int ch = 1; ch <= 13; ++ch) if (score[ch] > score[channel]) channel = ch;
        Serial.printf("[Motion] channel=%d score=%d senders=%d\n", channel, score[channel], UltraCsi::count());
        if (!channel) {
            { std::lock_guard<std::mutex> g(st->lock); st->phase = Empty; }
            while (!quit && !again) vTaskDelay(20);
            continue;
        }
        UltraCsi::tune(channel);
        mark();
        { std::lock_guard<std::mutex> g(st->lock); st->channel = channel; st->phase = Rest; }
        // ---- measure ----
        uint32_t second = millis(), eventFrom = 0, eventLast = 0;
        float peakStick = 0, peakRouter = 0;
        uint32_t oldFrom = 0, oldLast = 0; float oldStick = 0, oldRouter = 0;    // the first rule only writes to the log
        bool wasPaused = false;
        int seconds = 0;
        while (!quit && !again) {
            bool fresh = false;
            {
                std::lock_guard<std::mutex> g(st->lock);
                if (paused != wasPaused) { wasPaused = paused; for (int i = 0; i < st->n; ++i) { Core::restart(st->slot[i].track); st->slot[i].ratio = 0; st->slot[i].active = false; } }
                for (int k = 0; k < 64 && UltraCsi::next(s); ++k) {
                    int i = slotOf(s.source);
                    const auto &q = UltraCsi::source(s.source);
                    if (i < 0) {
                        if (st->n >= 20 || q.channel != channel || q.csi < before[s.source] + 10 || (!isStick(q) && known(q.mac))) continue;
                        i = st->n;
                        Slot &x = st->slot[i];
                        memset(&x, 0, sizeof x);
                        x.source = s.source; x.stick = isStick(q);
                        ++st->n;
                    }
                    Slot &x = st->slot[i];
                    x.heard = millis(); x.online = true; ++x.count;
                    if (paused) continue;
                    uint8_t a[Core::carriers];
                    UltraCsi::amplitudes(s, a);
                    if (Core::feed(x.track, s.us, a)) { x.ratio = x.track.ratio; fresh = true; }
                    // ratio: first rule, needs 10 s of calm; the display follows score/moving of the track
                }
                const uint32_t now = millis();
                int online = 0; bool ready = false;
                float ratio[20]; bool stick[20], active[20]; const Core::Track *tracks[20];
                for (int i = 0; i < st->n; ++i) {
                    Slot &x = st->slot[i];
                    if (x.online && now - x.heard > 3000) { x.online = x.active = false; x.ratio = 0; Core::restart(x.track); }
                    online += x.online; ready |= x.online && (x.stick ? x.track.scored : x.track.stepped);
                    tracks[i] = &x.track;
                    ratio[i] = x.ratio; stick[i] = x.stick;
                }
                if (fresh) {
                    float rs = 0, rr = 0; bool any = false;
                    Core::decide(ratio, stick, st->n, active);
                    for (int i = 0; i < st->n; ++i) { any |= active[i]; if (stick[i]) rs = max(rs, ratio[i]); else rr = max(rr, ratio[i]); }
                    if (any) {
                        if (!oldFrom) { oldFrom = now; oldStick = oldRouter = 0; }
                        oldLast = now; oldStick = max(oldStick, rs); oldRouter = max(oldRouter, rr);
                    }
                    Core::decideNew(tracks, stick, st->n, active);
                    rs = rr = 0; any = false;
                    for (int i = 0; i < st->n; ++i) {
                        Slot &x = st->slot[i];
                        x.active = active[i];
                        if (x.stick) rs = max(rs, x.track.score); else rr = max(rr, x.track.moving);
                        if (!x.active) continue;
                        any = true; x.hot = now;
                        st->peak = max(st->peak, max(1, Core::percentNew(Core::above(x.track, x.stick))));
                    }
                    if (any) {
                        st->last = now;
                        if (!eventFrom) { eventFrom = now; peakStick = peakRouter = 0; }
                        eventLast = now; peakStick = max(peakStick, rs); peakRouter = max(peakRouter, rr);
                    }
                }
                if (st->phase == Rest && ready) st->phase = Show;
                else if (st->phase == Show && !online) st->phase = Empty;
                else if (st->phase == Empty && online) st->phase = Show;
                if (now - second >= 1000) {
                    second += 1000; ++seconds;
                    memmove(st->history, st->history + 1, 59);
                    st->history[59] = uint8_t(st->peak); st->peak = 0;
                    for (int i = 0; i < st->n; ++i) { st->slot[i].perSecond = st->slot[i].count; st->slot[i].count = 0; }
                }
            }
            if (eventFrom && millis() - eventLast > 3000) {       // same rule as the PC test
                Serial.printf("[Motion] event at=%lu long=%lums stick=%.1f router=%.1f\n", (unsigned long)eventFrom,
                              (unsigned long)(eventLast - eventFrom), peakStick, peakRouter);
                eventFrom = 0;
            }
            if (oldFrom && millis() - oldLast > 3000) {
                Serial.printf("[Motion] old at=%lu long=%lums stick=%.1f router=%.1f\n", (unsigned long)oldFrom,
                              (unsigned long)(oldLast - oldFrom), oldStick, oldRouter);
                oldFrom = 0;
            }
            if (seconds >= 10) {
                seconds = 0;
                String t;
                for (int i = 0; i < st->n; ++i) { auto &x = st->slot[i]; t += String(x.stick ? " S" : " R") + String(x.perSecond) + "/s x" + String(x.ratio, 2) + " z" + String(x.stick ? x.track.score : x.track.moving, 1); if (x.stick) t += " g" + String(x.track.size, 0); }
                Serial.printf("[Motion] t=%lu ch=%d lost=%lu%s\n", (unsigned long)millis(), channel, (unsigned long)UltraCsi::lost(), t.c_str());
            }
            wait();
        }
    }
    ended = true;
    vTaskDelete(nullptr);
}
// ---- display side ----
static uint32_t movedSeen = 0, movedUntil = 0;
static bool sensorKnown = false, tiltOn = false;
static void end() {
    quit = true;
    while (!ended) delay(5);
    UltraCsi::stop();
    if (tiltOn) { ultraTiltClose(); tiltOn = false; }
    if (st) { st->~State(); free(st); st = nullptr; }
}
static bool begin(Frame &f) {
    f.phase = Empty;
    const char *why = UltraCsi::running() ? "Messprobe l\xC3\xA4uft" : nullptr;
    if (!why) {
        void *p = heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) st = new (p) State();
        why = st ? UltraCsi::start() : "Speicher knapp";
        if (!why) {
            st->phase = Search;
            quit = false; again = false; paused = false; ended = false;
            if (xTaskCreatePinnedToCore(task, "Motion", 6144, nullptr, 1, nullptr, 0) != pdPASS) { ended = true; why = "Speicher knapp"; }
        }
        if (why) end();
    }
    if (why) { panel("WLAN", "Bewegung", iAlert, "Messung geht nicht", why, "OK", iCheck, false); return false; }
    sensorKnown = false; movedUntil = 0; tiltOn = true;
    ultraTiltOpen(0, false); ultraTiltLoad();
    f.phase = Search;
    return true;
}
// Sensor missing: no pause while the watch is moved, everything else works.
static bool handled() {
    static uint32_t polled = 0;
    const uint32_t now = millis();
    if (now - polled > 1000) sensorKnown = false;   // the resting clock was in between and sets the same mark
    polled = now;
    ultraTiltSide(0, false);
    uint32_t at = 0;
    if (!ultraMoveSensor(at)) return false;
    if (!sensorKnown) { sensorKnown = true; movedSeen = at; }
    if (at != movedSeen) { movedSeen = at; movedUntil = millis() + 4000; }
    if (movedUntil && int32_t(millis() - movedUntil) >= 0) movedUntil = 0;
    return movedUntil != 0;
}
static bool read(Frame &f, Command c) {
    if (c == Start) return begin(f);
    if (c == Stop) { end(); return true; }
    if (!st) return false;
    if (c == Again) { again = true; f = Frame(); return true; }
    if (c == Skip) return false;
    previousMillis = millis();                       // the display stays on while this screen is open
    const bool hand = handled();
    std::lock_guard<std::mutex> g(st->lock);
    paused = hand;
    const uint32_t now = millis();
    static uint32_t shown = 0;
    const Phase phase = hand && st->phase == Show ? Moved : st->phase;
    bool change = phase != f.phase || st->n != f.n;
    const bool tick = now - shown >= 1000;      // numbers, trail and history once a second
    f.phase = phase; f.n = st->n; f.oriented = false; f.progress = st->progress;
    int total = 0; bool missing = false;
    for (int i = 0; i < st->n; ++i) {
        const Slot &x = st->slot[i]; Path &p = f.path[i];
        const auto &q = UltraCsi::source(x.source);
        if (change) { p.name = x.stick ? String("M5StickS3") : String(q.name); p.stick = x.stick; }
        const int strength = x.active ? max(1, Core::percentNew(Core::above(x.track, x.stick))) : 0;
        const int trail = x.active || !x.hot ? 0 : max(0, 4 - int((now - x.hot) / 1000));
        change |= p.online != x.online || (p.strength > 0) != (strength > 0) || p.trail != trail;
        p.online = x.online; p.strength = strength; p.trail = trail;
        p.dbm = q.rssi; p.packets = x.perSecond;
        total = max(total, strength);
        missing |= x.stick && !x.online;
    }
    change |= missing != f.missing;
    f.missing = missing; f.total = total;
    f.last = st->last ? int((now - st->last) / 1000) : -1;
    memcpy(f.history, st->history, sizeof f.history);
    if (!change && !(tick && phase == Show)) return false;
    shown = now;
    return true;
}
static const bool ready = (provider = read, true);
} // namespace Sense
} // namespace Motion
} // namespace UltraDp
