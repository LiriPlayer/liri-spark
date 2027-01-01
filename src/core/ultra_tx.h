#pragma once
#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include "ultra_mesh_limits.h"
#ifdef ESP_PLATFORM
#include <esp_timer.h>
#endif

namespace UltraTx {
constexpr int8_t powerDbm = -9;
constexpr float centerMHz = 868.3f;
constexpr uint32_t bandwidthHz = 125000; // 868.2375-868.3625 MHz, inside 868.0-868.6 MHz
constexpr uint8_t crDenominator = 5;
constexpr uint32_t limitUs = 12000000, marginUs = 10000, refillUsPerSec = 6000;
static_assert(limitUs + 3600 * refillUsPerSec < 36000000, "rolling hour");
// 433.05-434.79 MHz: 10 mW ERP, duty cycle max. 10 % (BAKOM RIR1008-05). Its own account, 9.7 % in any hour.
constexpr uint32_t limit433Us = 60000000, refill433UsPerSec = 80000;
static_assert(uint64_t(limit433Us) + 3600ull * refill433UsPerSec < 360000000ull, "rolling hour 433");

// SF9, 125 kHz, LDRO off, explicit header, CRC, CR 4/5, preamble 8.
constexpr uint32_t chatUs(size_t n) {
    return n && n <= 255 ? 1024u * (81u + 4u * crDenominator * ((8u*n + 8u + 35u) / 36u)) : 0;
}

// One monotonic token bucket. Boot never grants credit, even without RTC,
// NVS or SD. An arbitrary hour starts with at most 12 s and earns <=21.6 s.
// Freeze accrual from reservation through completion, including failed attempts.
struct Budget {
    uint32_t cap = limitUs, refill = refillUsPerSec;
    int64_t stamp = 0;
    uint32_t credit = 0;
    bool fault = false;
    uint32_t wait(int64_t now, uint32_t airUs, bool spend) {
        if (now < stamp) fault = true;
        if (fault || !airUs || airUs > cap - marginUs) return UINT32_MAX;
        const uint32_t charge = airUs + marginUs;
        const int64_t elapsed = now - stamp;
        const uint32_t earned = elapsed >= 2000000000LL ? cap :
            uint32_t(elapsed * refill / 1000000 > cap ? cap : elapsed * refill / 1000000);
        const uint32_t available = credit + earned > cap ? cap : credit + earned;
        if (charge > available) return (charge-available+refill-1)/refill;
        if (spend) {
            credit = available - charge;
            stamp = now;
        }
        return 0;
    }
    void finish(int64_t now) {
        if (now < stamp) fault = true;
        stamp = now;
    }
};

// External linkage of the inline function is essential: chat and Sub-GHz
// are compiled separately. Only one foreground tool can own the radio.
struct Shared {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    Budget budget, budget433{limit433Us, refill433UsPerSec};
    Budget &at(uint32_t hz) { return hz < 500000000 ? budget433 : budget; }
    char reason[40] = {};
};
inline Shared &shared() { static Shared state; return state; }

template<class Cancel>
inline const char *attempt(SX1262 &radio, uint8_t *data, size_t len,
                           uint32_t expected, Cancel cancel) {
    auto &s = shared();
    if (s.busy.test_and_set()) return "Funk belegt";
    struct Release { ~Release(){ shared().busy.clear(); } } release;
    if (!data || !len || len > 255 || !expected || radio.getTimeOnAir(len) != expected)
        return "Sendezeit falsch";
    if (cancel()) return "Abgebrochen";
    if (!prepareBoardLoRaRadio()) return "Antenne prüfen";
    if (radio.standby() || radio.setOutputPower(powerDbm)) return "TX-Pegel Fehler";
    const uint32_t wait = s.budget.wait(esp_timer_get_time(), expected, true);
    if (wait == UINT32_MAX) return "Zeitfehler";
    if (wait) {
        snprintf(s.reason,sizeof(s.reason),"Warte %lu s",(unsigned long)wait);
        Serial.printf("[SubGHz] TX wait=%lu s\n",(unsigned long)wait);
        return s.reason;
    }
    if (cancel()) return "Abgebrochen";
    // Single packet. Never refund or repeat, even on timeout.
    const int64_t start = esp_timer_get_time();
    const int state = radio.transmit(data,len);
    const int64_t end = esp_timer_get_time();
    s.budget.finish(end);
    Serial.printf("[SubGHz] TX bytes=%u us=%lu dBm=%d internal rc=%d driver_us=%ld\n",
                  unsigned(len),(unsigned long)expected,int(powerDbm),state,(long)(end-start));
    return state || end-start+1000 < expected ? "Sendefehler" : nullptr;
}
}
