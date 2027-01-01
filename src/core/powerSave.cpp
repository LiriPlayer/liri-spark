#include "powerSave.h"
#include "display.h"
#include "settings.h"

// eigen 26.12.2026: previousMillis is written by the running tool on the other core. If that happens between
// millis() and reading it, the plain difference is -1 = 49 days: the watch would dim and show the face in the
// middle of a film. A time in the future simply means «just now».
static unsigned long idleMs() {
    const unsigned long now = millis();
    const long d = (long)(now - previousMillis);
    static uint32_t hits = 0;
    if (d < 0) {
        if (++hits <= 5) Serial.printf("[Power] activity %ld ms ahead, ignored (%u)\n", -d, (unsigned)hits);
        return 0;
    }
    return (unsigned long)d;
}

// W1: a tap that only woke the dimmed screen gives 5 s. Any later input moves previousMillis on: normal time again.
static volatile unsigned long glanceAt = 0;
static volatile bool glance = false;
bool ultraGlanceWake() {
    if (!wakeUpScreen()) return false;
    glanceAt = previousMillis;
    glance = true;
    return true;
}

/* Check if it's time to put the device to sleep */
#define SCREEN_OFF_DELAY 5000

void fadeOutScreen(int startValue) {
    for (int brightValue = startValue; brightValue >= 0; brightValue -= 1) {
        setBrightness(max(brightValue, 0), false);
        delay(5);
    }
    turnOffDisplay();
}

void checkPowerSaveTime() {
#if __has_include(<ultra_ui.h>)
    extern volatile bool ultraResting;
    if (ultraResting) return;
    // eigen Build 13: a running tool gets the dimmed face with its status,
    // never a dark screen (the tool keeps working behind the face).
    extern bool ultraToolRunning();
    extern void ultraRequestHome();
    extern bool ultraToolAttentionActive();
    extern bool ultraOverlayBusy();
    extern bool ultraInApp();
    extern bool ultraAwake();
    // eigen 13f: inside a tool or its own menus the screen stays bright
    // for at least 1 min; the watch face (also over a running tool) keeps the
    // normal time (20 s).
    extern volatile int ultraViewing;
    const unsigned long appMs = ultraViewing > 0 ? 300000UL : 60000UL; // N2: 5 min with an open signal
    unsigned long dimMs = (unsigned long)bruceConfig.dimmerSet * 1000UL;
    if (bruceConfig.dimmerSet != 0 && !ultraOverlayBusy() && ultraInApp() && dimMs < appMs) dimMs = appMs;
    if (glance && previousMillis != glanceAt) glance = false;
    if (glance && dimMs > 5000UL) dimMs = 5000UL;
    if (ultraToolRunning()) {
        if (ultraAwake()) return;
        if (bruceConfig.dimmerSet == 0 || dimmer || isSleeping) return;
        if (idleMs() >= dimMs) {
            dimmer = true;
            // Dim, but keep a tool's own view (a firing alarm) in front: only
            // slide the watch face over the tool when nothing is demanding the screen.
            if (!ultraToolAttentionActive()) ultraRequestHome();
            setBrightness(min(8, int(bruceConfig.bright)), false);
        }
        return;
    }
#endif
    if (bruceConfig.dimmerSet == 0) return;

    unsigned long elapsed = idleMs();
    int startDimmerBright = bruceConfig.bright / 3;
#if __has_include(<ultra_ui.h>)
    unsigned long dimmerSetMs = dimMs;
#else
    int dimmerSetMs = bruceConfig.dimmerSet * 1000;
#endif

    if (elapsed >= dimmerSetMs && !dimmer && !isSleeping) {
        dimmer = true;
        setBrightness(startDimmerBright, false);
    } else if (elapsed >= (dimmerSetMs + SCREEN_OFF_DELAY) && !isScreenOff && !isSleeping) {
        isScreenOff = true;
        fadeOutScreen(startDimmerBright);
    }
}

void sleepModeOn() {
    isSleeping = true;
    setCpuFrequencyMhz(80);

    int startDimmerBright = bruceConfig.bright / 3;

    fadeOutScreen(startDimmerBright);

    panelSleep(true); //  power down screen

    disableCore0WDT();
#if SOC_CPU_CORES_NUM > 1
    disableCore1WDT();
#endif
    disableLoopWDT();
    delay(200);
}

void sleepModeOff() {
    isSleeping = false;
    setCpuFrequencyMhz(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);

    panelSleep(false); // wake the screen back up

    getBrightness();
    enableCore0WDT();
#if SOC_CPU_CORES_NUM > 1
    enableCore1WDT();
#endif
    enableLoopWDT();
    feedLoopWDT();
    delay(200);
}
