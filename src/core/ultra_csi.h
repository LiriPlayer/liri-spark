// WLAN-Messwege fuer «Bewegung» (user 30.12.2026 «Go beides», PLAN: vorbereitung/bewegung/PLAN.md).
// No login, no network: the watch sends the usual probe request, every router in reach answers. Kept are only
// sender address, name, level and the channel state (CSI); contents and other people's devices are ignored.
#pragma once
#include <stdint.h>
namespace UltraCsi {
constexpr int maxSources = 48, carriers = 52;
struct Source {
    uint8_t mac[6]; char name[33]; uint8_t channel;    // the channel the sender itself names
    volatile int8_t rssi;
    volatile uint32_t beacons, answers, ofdm, csi;     // ofdm: packets that can carry CSI at all
};
struct Sample { uint32_t us; uint8_t source; int8_t rssi; uint8_t len; int8_t iq[128]; };
const char *start();                 // nullptr = running, otherwise the reason. Needs ~50 KB internal RAM.
void stop();                         // WLAN is off afterwards
bool running();
bool tune(int channel);
bool call();                         // one probe request at 6 Mbit/s
int count();
const Source &source(int i);
bool next(Sample &s);                // oldest sample not read yet
uint32_t lost();
void amplitudes(const Sample &s, uint8_t *out);   // 52 carriers, -26 … +26 without the middle
} // namespace UltraCsi
