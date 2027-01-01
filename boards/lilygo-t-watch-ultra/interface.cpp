#include "core/bus_HAL.h"
#include "core/display.h"
#include "core/powerSave.h"
#include "core/utils.h"
#include "hal/device.h"
#include "hal/inputs/buttons.h"
#include "hal/inputs/touch.h"
#include <Wire.h>
#include <XPowersLib.h>
#include <globals.h>
#include "core/ultra_menu_state.h"
#include "core/ultra_activity.h"
#include "core/ultra_raw.h"
#include <interface.h>

// GPIO expander (XL9555, register-compatible with the PCA9555)
#include <IoExpanderXL9555.hpp>

// Haptic motor driver (DRV2605 on the system I2C bus)
#include "HapticDrivers.hpp"

XPowersAXP2101 PPM;
IoExpanderXL9555 xio;
HapticDriver_DRV2605 drv;
extern bool ultraHapticsEnabled;
extern volatile bool ultraSwipeEnabled;
volatile bool ultraOnFace=false, ultraPullDown=false;

// STATUS1 bit 5 includes a full battery on USB. Charging alone is insufficient.
int ultraDischargePercent() {
    inputLock();
    const int a=PPM.readRegister(XPOWERS_AXP2101_STATUS1);
    const int b=PPM.readRegister(XPOWERS_AXP2101_STATUS2);
    const int percent=PPM.getBatteryPercent();
    inputUnlock();
    if(a<0 || b<0 || (a&0x20) || (b>>5)!=2 || percent<1 || percent>100) return -1;
    return percent;
}
// US1: power on the USB socket (PC or charger). 1 yes, 0 no, -1 chip did not answer.
int ultraCable() {
    inputLock();
    const int a=PPM.readRegister(XPOWERS_AXP2101_STATUS1);
    const int b=PPM.readRegister(XPOWERS_AXP2101_STATUS2);
    inputUnlock();
    return a<0 || b<0 ? -1 : (a&0x20) && !(b&0x08);
}
extern volatile int ultraDragX, ultraDragY;
extern volatile bool ultraSwipeVertical;
#include <atomic>
// A3 module drag: 0 none, 1 finger resting, 2 taken by the menu, 3 released, 4 cancelled.
// While taken, the release makes neither tap nor page change.
std::atomic<int> ultraGrab{0};
volatile uint32_t ultraGrabAt = 0;
volatile int ultraGrabX = 0, ultraGrabY = 0, ultraFingerX = 0, ultraFingerY = 0;
volatile bool ultraFingerDown = false; // eigen A10 (#8): a finger is on the glass right now
static void ultraGrabEnd(int taken) {
    int s = 2;
    if (ultraGrab.compare_exchange_strong(s, taken)) return;
    s = 1;
    ultraGrab.compare_exchange_strong(s, 0);
}
static bool liftPmu = false;
// ALDO4 is dedicated to BHI260AP on the Ultra. Read the register back
// explicitly so an I2C failure cannot be mistaken for "off".
bool ultraLiftPower(bool on) {
    if (!liftPmu) return false;
    inputLock();
    const bool wrote = on ? PPM.enableALDO4() : PPM.disableALDO4();
    const int state = PPM.readRegister(XPOWERS_AXP2101_LDO_ONOFF_CTRL0);
    inputUnlock();
    const bool ok = wrote && state >= 0 && bool(state & 8) == on;
    Serial.printf("[Lift] ALDO4 %s %s\n", on ? "on" : "off", ok ? "verified" : "failed");
    return ok;
}
static bool powerKeyReady = false, hapticReady = false;
static bool hapticNews = false; static uint32_t hapticNewsEnd = 0; // FF17: other waveform is loaded
static constexpr int kUltraPmuInt = 7; // AXP2101 interrupt, active low

// GPIOs (https://wiki.lilygo.cc/products/t-watch-series/t-watch-ultra/)
#define BOOT_BTN 0
#define NFC_CS 4
#define NFC_INT 5
#define TP_INT 12
#define GNSS_RX 44 // MIA-M10Q TX output -> ESP32 UART RX (LilyGO pins_arduino.h: GPS_RX 44)
#define GNSS_TX 43 // MIA-M10Q RX input  <- ESP32 UART TX (LilyGO pins_arduino.h: GPS_TX 43)

// XL9555 IO expander ports
#define EXPANDS_DRV_EN 6     // DRV2605 haptic enable
#define EXPANDS_DISP_EN 7    // display power enable
#define EXPANDS_TOUCH_RST 8  // CST9217 touch reset
#define EXPANDS_SD_DET 10    // microSD card detect
#define EXPANDS_LORA_RF_SW 11// antenna switch: HIGH = built-in LoRa antenna, LOW = USB
#include "../../src/core/ultra_antenna.h"

// AXP2101 rails (LilyGo factory assignment):
// ALDO1 SD card / ALDO2 display / ALDO3 radio (LoRa) / ALDO4 sensor (1.8V)
// BLDO1 GNSS / BLDO2 speaker amp / DLDO1 NFC

static DeviceTouch touchCfg() {
    DeviceTouch cfg;
    // Reset runs through the XL9555 (EXPANDS_TOUCH_RST), pulsed in
    // _post_setup_gpio() right before hal_touch_init(), so pin_rst stays -1.
    cfg.pin_rst = -1;
    cfg.pin_irq = TP_INT;
    cfg.i2c_bus = &Wire;
    // Known CST92xx-family chip (CST9217) at 0x1A -- skip the shared CST8XX
    // driver's auto-probe (CST226/CST8XX first), which would pulse RST and
    // poke foreign register maps before reaching the right driver.
    cfg.cst8xx_model = 2; // TouchDrv_CST92XX
    // Inverse of the canvas rotation relative to native portrait (3).
    // CST9217 applies swap first, then mirrors around inclusive maxima.
    // logical r:              0      1      2      3
    const bool swapXY[4]  = {true,  false, true,  false};
    const bool mirrorX[4] = {false, true,  true,  false};
    const bool mirrorY[4] = {true,  true,  false, false};
    for (int i = 0; i < 4; i++) {
        cfg.SwapXY[i] = swapXY[i];
        cfg.MirrorX[i] = mirrorX[i];
        cfg.MirrorY[i] = mirrorY[i];
    }
    return cfg;
}

static DeviceButtons buttonsCfg() { return DeviceButtons{BOOT_BTN}; }

/***************************************************************************************
** Function name: _setup_gpio()
** Description:   initial setup for the device
***************************************************************************************/
void _setup_gpio() {
    // bclk, ws, dout, mclk (MAX98357A)
    bruceConfigPins.speaker_bus = {(gpio_num_t)9, (gpio_num_t)10, (gpio_num_t)11, GPIO_NUM_NC};
    // clk, data, ws, type (T3902 PDM microphone)
    bruceConfigPins.mic_bus = {(gpio_num_t)17, (gpio_num_t)18, GPIO_NUM_NC, MIC_TYPE_PDM};
    bruceConfigPins.i2c_bus = {(gpio_num_t)3, (gpio_num_t)2};   // sda, scl
    bruceConfigPins.sys_i2c = {(gpio_num_t)3, (gpio_num_t)2};   // sda, scl
    // No IR LED, no one-pin RF header, no Grove on this board
    bruceConfigPins.rfTx = -1;
    bruceConfigPins.rfRx = -1;
    bruceConfigPins.irTx = -1;
    bruceConfigPins.irRx = -1;
    // The only external header wires GPIO43/44, shared with the GNSS UART
    bruceConfigPins.uart_bus = {(gpio_num_t)GNSS_RX, (gpio_num_t)GNSS_TX}; // rx, tx
    bruceConfigPins.gps_bus = {(gpio_num_t)GNSS_RX, (gpio_num_t)GNSS_TX};  // rx, tx
    // BadUSB goes over the native USB-OTG port
    // Board's default/generic SPI bus (sck, miso, mosi, cs): SD card, NFC and
    // LoRa all hang off it
    bruceConfigPins.outer_bus = {(gpio_num_t)35, (gpio_num_t)33, (gpio_num_t)34, (gpio_num_t)21};
    bruceConfigPins.SDCARD_bus = {(gpio_num_t)35, (gpio_num_t)33, (gpio_num_t)34, (gpio_num_t)21};
    bruceConfigPins.ST25R_bus = {
        (gpio_num_t)35, (gpio_num_t)33, (gpio_num_t)34, (gpio_num_t)NFC_CS, (gpio_num_t)NFC_INT,
        GPIO_NUM_NC
    }; // sck, miso, mosi, cs, irq, -
    // No CC1101, NRF24, PN532/RC522 or W5500 on this board
    bruceConfigPins.CC1101_bus = {GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC};
    bruceConfigPins.NRF24_bus = {GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC};
    bruceConfigPins.PN532_bus = {GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC};
#if !defined(LITE_VERSION)
    bruceConfigPins.W5500_bus = {GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC};
    bruceConfigPins.LoRa_bus = {
        (gpio_num_t)35, (gpio_num_t)33, (gpio_num_t)34, (gpio_num_t)36, (gpio_num_t)47, (gpio_num_t)14
    }; // sck, miso, mosi, cs, rst(io0), dio1(io2)
#endif

    // No CC1101 / NRF24 hardware: hide those menus by default
    bruceConfig.disabledMenus.push_back("RF");
    bruceConfig.disabledMenus.push_back("NRF24");

    // Park every SPI chip-select HIGH so the panel/SD/NFC/LoRa never see
    // stray clocks during bus setup
    const uint8_t csPins[] = {TFT_CS, NFC_CS, (uint8_t)bruceConfigPins.SDCARD_bus.cs
#if !defined(LITE_VERSION)
        ,
        (uint8_t)bruceConfigPins.LoRa_bus.cs
#endif
    };
    for (auto pin : csPins) {
        pinMode(pin, OUTPUT);
        digitalWrite(pin, HIGH);
    }
    pinMode(bruceConfigPins.ST25R_bus.io0, INPUT); // ST25R3916 interrupt

    setSysI2CBus(&Wire); // PMU, RTC, touch, haptic and the IO expander
#if defined(HAS_RTC)
    _rtc.setWire(getSysI2CBus());
#endif
    Wire.begin(bruceConfigPins.sys_i2c.sda, bruceConfigPins.sys_i2c.scl);

    // Power management (AXP2101 at 0x34)
    auto startPmu=[](){return PPM.init(Wire, bruceConfigPins.sys_i2c.sda, bruceConfigPins.sys_i2c.scl, AXP2101_SLAVE_ADDRESS);};
    bool pmuOK=startPmu();
    if(!pmuOK) { delay(40); pmuOK=startPmu(); }
    if (pmuOK) {
        PPM.setSysPowerDownVoltage(3300);
        PPM.setChargeTargetVoltage(XPOWERS_AXP2101_CHG_VOL_4V2);
        // Battery is 1100 mAh; LilyGO recommends charging below half capacity
        PPM.setChargerConstantCurr(XPOWERS_AXP2101_CHG_CUR_500MA);
        PPM.setPrechargeCurr(XPOWERS_AXP2101_PRECHARGE_50MA);
        PPM.setChargerTerminationCurr(XPOWERS_AXP2101_CHG_ITERM_25MA);
        // Rails, at the LilyGO factory voltages
        PPM.setALDO1Voltage(3300);  // SD card
        PPM.enableALDO1();
        PPM.setALDO2Voltage(3300);  // Display
        PPM.enableALDO2();
        PPM.setALDO3Voltage(3300);  // Radio (LoRa)
        PPM.enableALDO3();
        PPM.setALDO4Voltage(1800);  // Sensor (BHI260AP)
        liftPmu = true;
        ultraLiftPower(false);
        PPM.setBLDO1Voltage(3300);  // GNSS
        PPM.enableBLDO1();
        PPM.setBLDO2Voltage(3300);  // Speaker amplifier
        PPM.enableBLDO2();
        PPM.setDLDO1Voltage(3300);  // NFC (ST25R3916)
        PPM.enableDLDO1();
        PPM.disableDC2();
        PPM.disableDC3();
        PPM.disableDC4();
        PPM.disableDC5();
        PPM.disableCPUSLDO();
        PPM.disableDLDO2();
        // Keep hardware shutdown independent of menu navigation.
        // Holding POWER for 6 s turns the watch off in hardware (REG 22h bit1 on,
        // bit0 off = power off instead of restart), even if the firmware hangs.
        const int pwroffBefore = PPM.readRegister(XPOWERS_AXP2101_PWROFF_EN);
        PPM.setPowerKeyPressOnTime(XPOWERS_POWERON_128MS);
        PPM.setPowerKeyPressOffTime(XPOWERS_POWEROFF_6S);
        PPM.enableLongPressShutdown();
        PPM.setLongPressPowerOFF();
        Serial.printf(
            "[Liri] pmu key: 22h %02X->%02X 27h %02X\n",
            pwroffBefore & 0xFF,
            PPM.readRegister(XPOWERS_AXP2101_PWROFF_EN) & 0xFF,
            PPM.readRegister(XPOWERS_AXP2101_IRQ_OFF_ON_LEVEL_CTRL) & 0xFF
        );
        // No battery temperature sensing on this board
        PPM.disableTSPinMeasure();
        PPM.enableBattDetection();
        PPM.enableVbusVoltageMeasure();
        PPM.enableBattVoltageMeasure();
        PPM.enableSystemVoltageMeasure();
        PPM.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
        PPM.clearIrqStatus();
        pinMode(kUltraPmuInt, INPUT_PULLUP);
        powerKeyReady = PPM.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ);
        if (!powerKeyReady) Serial.println("POWER short press unavailable");
    } else {
        Serial.println("AXP2101 not found");
    }

    // IO expander (XL9555 at 0x20)
    bool expanderOK = xio.begin(Wire, 0x20);
    if (!expanderOK) {
        delay(30);
        expanderOK = xio.begin(Wire, 0x20);
    }
    if (expanderOK) {
        const uint8_t expands[] = {EXPANDS_DRV_EN, EXPANDS_DISP_EN, EXPANDS_TOUCH_RST};
        for (auto pin : expands) {
            xio.pinMode(pin, OUTPUT);
            xio.digitalWrite(pin, HIGH);
            delay(1);
        }
        xio.pinMode(EXPANDS_SD_DET, INPUT);
        xio.pinMode(EXPANDS_LORA_RF_SW, OUTPUT);
        xio.digitalWrite(EXPANDS_LORA_RF_SW, HIGH); // use the built-in LoRa antenna
    } else {
        Serial.println("Initializing expander failed");
    }

    // Haptic driver (DRV2605 at 0x5A)
    // SensorLib's signature is begin(Wire, addr, sda, scl): passing sda/scl here
    // used pin 3 as the I2C address and re-initialised Wire with wrong pins, which
    // broke the whole system I2C bus. Wire already runs on the sys_i2c pins.
    if (!drv.begin(Wire, 0x5A)) {
        Serial.println("Failed to find DRV2605.");
    } else {
        drv.selectLibrary(1);
        hapticReady = drv.setMode(HapticMode::INTERNAL_TRIGGER);
        drv.setWaveform(0, 9); // Soft Bump 30%, single impulse
        drv.setWaveform(1, 0);
    }

    // Onboard NFC is the ST25R3916; onboard radio is an SX1262
    bruceConfigPins.rfidModule = ST25R3916_SPI_MODULE;
    bruceConfigPins.gpsBaudrate = 38400; // MIA-M10Q default

    hal_buttons_init(buttonsCfg(), 1);
}

/***************************************************************************************
** Function name: _post_setup_gpio()
** Description:   second stage gpio setup to make a few functions work
***************************************************************************************/
void _post_setup_gpio() {
    // Touch reset lives on the IO expander: pulse it right before the
    // controller probe (hal_touch_init leaves pin_rst alone at -1)
    xio.digitalWrite(EXPANDS_TOUCH_RST, LOW);
    delay(20);
    xio.digitalWrite(EXPANDS_TOUCH_RST, HIGH);
    delay(60);
    if (!hal_touch_init(touchCfg(), 0x1A)) { Serial.println("Touch IC not Started"); }
}

/***************************************************************************************
** Function name: getBattery()
** Description:   Delivers the battery value from 1-100
***************************************************************************************/
uint16_t ultraBatteryMillivolt() {
    inputLock();
    const uint16_t mv = PPM.getBattVoltage();
    inputUnlock();
    return mv;
}
int getBattery() {
    // eigen B5: the watch face over a tool calls this with the display lock held, while the input side may hold
    // its lock and wait for the display (setBrightness). Both waited for ever. Busy -> last known value.
    extern bool inputTryLock(uint32_t ms);
    static std::atomic<int> last{0};
    if (!inputTryLock(40)) return last;
    int percent = PPM.getBatteryPercent(); // the lock serializes AXP register access with POWER handling
    inputUnlock();
    percent = (percent < 0) ? 0 : (percent >= 100) ? 100 : percent;
    last = percent;
    return percent;
}

/*********************************************************************
** Function: setBrightness
** The AMOLED has no backlight rail; brightness is a CO5300 register.
**********************************************************************/
void _setBrightness(uint8_t brightval) {
#if defined(GUITION_AUTO_CANVAS)
    // The canvas refresh task flushes over the same QSPI bus; hold the display
    // mutex so this register write never interleaves with a flush.
    GuitionCanvasGuard guard(false);
#endif
    auto *panel = static_cast<Arduino_CO5300 *>(tft.outputDriver());
    if (panel) panel->setBrightness(brightval * 254 / 100);
}

// 25.12.2026: deep sleep left the last picture on the AMOLED at full brightness.
void ultraPanelOff() {
#if defined(GUITION_AUTO_CANVAS)
    GuitionCanvasGuard guard(false);
#endif
    auto *panel = static_cast<Arduino_CO5300 *>(tft.outputDriver());
    if (panel) { panel->setBrightness(0); panel->displayOff(); }
}

// InputHandler already holds the recursive input lock. The settings screen
// may also request one tick when feedback is re-enabled.
void ultraHapticTick() {
    inputLock();
    static uint32_t lastTick = 0;
    const uint32_t now = millis();
    if (hapticReady && ultraHapticsEnabled && now - lastTick >= 100 && int32_t(now - hapticNewsEnd) >= 0) {
        lastTick = now;
        if (hapticNews) { drv.setWaveform(0, 9); drv.setWaveform(1, 0); hapticNews = false; }
        drv.run();
    }
    inputUnlock();
}

// FF17 (Go user 31.12.2026): something arrived while nobody looks. As fine as the touch tick (FF18).
// times 1 = one tick, 2 = two ticks. The driver plays the sequence alone, nobody waits.
void ultraHapticNews(int times) {
    inputLock();
    if (hapticReady && ultraHapticsEnabled) {
        int slot = 0;
        for (int i = 0; i < constrain(times, 1, 3); ++i) {
            if (i) drv.setWaveform(slot++, 0x80 | 15); // 150 ms pause
            drv.setWaveform(slot++, 9);                // Soft Bump 30 % (user 31.12.2026: ganz fein)
        }
        drv.setWaveform(slot, 0);
        hapticNews = true;
        hapticNewsEnd = millis() + 400u * times;
        drv.run();
    }
    inputUnlock();
}

static bool takePowerHome() {
    if (!powerKeyReady || digitalRead(kUltraPmuInt) != LOW) return false;
    // Only query the PMU on an asserted IRQ. Do not mistake read errors (-1)
    // for key events or dispatch twice if the write-one-to-clear failed.
    static uint32_t lastRead = 0;
    const uint32_t now = millis();
    if (now - lastRead < 50) return false;
    lastRead = now;
    constexpr uint8_t mask = XPOWERS_AXP2101_PKEY_SHORT_IRQ >> 8;
    const int status = PPM.readRegister(XPOWERS_AXP2101_INTSTS2);
    if (status < 0 || !(status & mask)) return false;
    return PPM.writeRegister(XPOWERS_AXP2101_INTSTS2, mask) == 0;
}

volatile uint32_t ultraTapSeq = 0, ultraHeldTapSeq = 0;
volatile int ultraTapX = 0, ultraTapY = 0;
namespace {
UltraRawEvent rawRing[16];
uint8_t rawHead = 0, rawCount = 0, rawLastN = 0;
portMUX_TYPE rawMux = portMUX_INITIALIZER_UNLOCKED;
void rawPush(UltraRawEvent e) {
    e.at = millis();
    portENTER_CRITICAL(&rawMux);
    e.move = e.n == rawLastN;
    rawLastN = e.n;
    UltraRawEvent &last = rawRing[(rawHead + rawCount + 15) & 15];
    if (e.move && rawCount && last.move) last = e; // only the newest position of a movement counts
    else {
        if (rawCount == 16) { rawHead = (rawHead + 1) & 15; --rawCount; }
        rawRing[(rawHead + rawCount++) & 15] = e;
    }
    portEXIT_CRITICAL(&rawMux);
}
void rawClear() {
    portENTER_CRITICAL(&rawMux);
    rawCount = rawLastN = 0;
    portEXIT_CRITICAL(&rawMux);
}
} // namespace
bool ultraRawPop(UltraRawEvent &e) {
    portENTER_CRITICAL(&rawMux);
    const bool any = rawCount;
    if (any) { e = rawRing[rawHead]; rawHead = (rawHead + 1) & 15; --rawCount; }
    portEXIT_CRITICAL(&rawMux);
    return any;
}
extern bool ultraGlanceWake(); // powerSave.cpp
volatile bool ultraRawMode = false;
volatile int ultraTouch2X = 0, ultraTouch2Y = 0;
volatile uint8_t ultraTouchN = 0;
struct UltraContact {
    bool rawWas = false;
    // Raw mode: only the finger points, no tap/swipe/page flags. Waking the screen still eats the touch.
    void updateRaw(bool down, const BruceTouchPoint &p, uint32_t now) {
        if (down) {
            missing = false;
            if (!active) {
                active = true;
                cancelled = isSleeping || ultraGlanceWake();
                extern bool ultraRinging();
                if (isSleeping || ultraRinging()) AnyKeyPress = true;
            }
            previousMillis = now;
            if (cancelled) return;
            UltraRawEvent e{};
            e.n = ultraTouchN > 1 ? 2 : 1;
            e.x[0] = p.x; e.y[0] = p.y;
            if (e.n > 1) { e.x[1] = ultraTouch2X; e.y[1] = ultraTouch2Y; }
            rawPush(e);
            return;
        }
        if (!active) return;
        if (!missing) { missing = true; missingSince = now; return; } // one missing sample is no release
        if (now - missingSince < 30) return;
        active = false;
        rawPush(UltraRawEvent{});
    }
    BruceTouchPoint start{};
    bool active = false, swipeMode = false, cancelled = false, missing = false;
    uint32_t missingSince = 0, began = 0;
    int direction = 0;

    void clearDrag() {
        ultraDragX = 0;
        ultraDragY = 0;
        ultraFingerDown = false; // eigen A10 (#8): finger released
    }
    void cancel() {
        cancelled = true;
        clearDrag();
        ultraGrabEnd(4);
    }
    void update(bool down, const BruceTouchPoint &p, uint32_t now) {
        const bool raw = ultraRawMode;
        if (raw != rawWas) { // a finger lying across the change belongs to neither screen
            rawWas = raw;
            rawClear();
            if (active) cancel();
        }
        if (raw) { updateRaw(down, p, now); return; }
        const bool swipe = ultraSwipeEnabled;
        if (active && swipe != swipeMode) cancel();
        if (down) {
            missing = false;
            if (!active) {
                active = true;
                swipeMode = swipe;
                start = p;
                began = now;
                direction = 0;
                cancelled = isSleeping || ultraGlanceWake();
                if (isSleeping) AnyKeyPress = true;
                ultraGrab = 0;
                // eigen A10 (#8): expose a live finger so sliders (brightness) can follow a drag;
                // the swipe classifier below never sets touchPoint during a drag.
                ultraFingerX = p.x;
                ultraFingerY = p.y;
                if (!cancelled) ultraFingerDown = true;
                if (!cancelled && swipe) {
                    ultraGrabX = ultraFingerX = p.x;
                    ultraGrabY = ultraFingerY = p.y;
                    ultraGrabAt = now;
                    ultraGrab = 1;
                }
                if (!cancelled && !swipe && hal_touch_apply(start, false)) ultraHapticTick();
                return;
            }
            if (cancelled) return;
            previousMillis = now;
            if (!swipe) {
                // Some dialogs explicitly request sustained input (file picker).
                // Never repeat the vibration or submit a second ordinary tap.
                if (LongPress && digitalRead(BOOT_BTN) == HIGH) hal_touch_apply(p, false);
                return;
            }
            const int dx = int(p.x) - int(start.x), dy = int(p.y) - int(start.y);
            ultraFingerX = p.x;
            ultraFingerY = p.y;
            if (ultraGrab == 2) return;
            if (max(abs(dx), abs(dy)) >= 24) { // moved before the hold: a swipe, no module drag
                int resting = 1;
                ultraGrab.compare_exchange_strong(resting, 0);
            }
            ultraDragX = dx;
            ultraDragY = dy;
            const int delta = abs(dx) >= abs(dy) ? dx : dy;
            if (!direction && abs(delta) >= (ultraOnFace ? 18 : 38)) direction = delta < 0 ? 1 : -1;
            return;
        }
        if (!active) return;
        // A single missing sample does not prove release on CST9217.
        if (!missing) {
            missing = true;
            missingSince = now;
            return;
        }
        if (now - missingSince < 30) return;
        active = false;
        const bool pull = ultraOnFace && start.y <= 88 && ultraDragY >= 55 && ultraDragY > abs(ultraDragX);
        ultraSwipeVertical = abs(ultraDragY) > abs(ultraDragX);
        clearDrag();
        const bool grabbed = ultraGrab == 2;
        ultraGrabEnd(3);
        if (grabbed) return;
        if (cancelled || !swipeMode || isSleeping || wakeUpScreen()) return;
        if (direction) {
            if (ultraOnFace && !pull) return; // never turn a drag on the dial into a page or tap
            if (pull) ultraPullDown = true;
            else if (direction > 0) NextPagePress = true;
            else PrevPagePress = true;
            AnyKeyPress = true;
        } else {
            if (hal_touch_apply(start, false)) ultraHapticTick();
            // eigen 14g2: the input task clears touchPoint after ~85 ms. Keep the
            // released tap with a sequence number for loops that draw or write SD longer.
            if (touchPoint.pressed) {
                ultraTapX = touchPoint.x;
                ultraTapY = touchPoint.y;
                const uint32_t next = ultraTapSeq + 1;
                ultraHeldTapSeq = missingSince - began >= 600 ? next : 0;
                ultraTapSeq = next;
            }
        }
    }
};

// eigen 13f, USB test only: "nav touch:x,y ms" holds a finger at screen x,y
// for ms, through the same input path as the real touch controller.
volatile int ultraFakeTouchX = 0, ultraFakeTouchY = 0;
volatile uint32_t ultraFakeTouchUntil = 0;
// "nav drag:x1,y1,x2,y2[,x3,y3,x4,y4] ms": finger 1 moves 1->2, optional finger 2 moves 3->4 (pinch).
volatile int ultraFakeDrag[8] = {0};
volatile uint32_t ultraFakeDragFrom = 0, ultraFakeDragMs = 0;
volatile uint8_t ultraFakeDragN = 0;
volatile int ultraFakePath = 0; // "nav grab:": number of points, rests 800 ms on the first
static bool ultraTouchRead(BruceTouchPoint &p) {
    if (ultraFakePath) {
        const int n = ultraFakePath, d = max(1, int(ultraFakeDragMs));
        const int t = int(millis() - ultraFakeDragFrom) - 800, seg = t < 0 ? 0 : t / d;
        if (seg < n - 1) {
            const int k = t < 0 ? 0 : min(1000, (t - seg * d) * 2000 / d); // half moving, half resting
            auto at = [&](int i) { return ultraFakeDrag[i] + (ultraFakeDrag[i + 2] - ultraFakeDrag[i]) * k / 1000; };
            p.x = at(seg * 2); p.y = at(seg * 2 + 1); p.pressed = true;
            ultraTouchN = 1;
            return true;
        }
        ultraFakePath = 0;
    }
    if (ultraFakeDragN) {
        const uint32_t t = millis() - ultraFakeDragFrom, d = ultraFakeDragMs;
        if (t < d) {
            const int k = (int)min<uint32_t>(1000, t * 1250 / d); // rests on the target at the end
            auto at = [&](int i) { return ultraFakeDrag[i] + (ultraFakeDrag[i + 2] - ultraFakeDrag[i]) * k / 1000; };
            p.x = at(0); p.y = at(1); p.pressed = true;
            ultraTouchN = ultraFakeDragN;
            if (ultraFakeDragN > 1) { ultraTouch2X = at(4); ultraTouch2Y = at(5); }
            return true;
        }
        ultraFakeDragN = 0;
    }
    const uint32_t until = ultraFakeTouchUntil;
    if (until) {
        if (int32_t(until - millis()) > 0) {
            p.x = ultraFakeTouchX;
            p.y = ultraFakeTouchY;
            p.pressed = true;
            ultraTouchN = 1;
            return true;
        }
        ultraFakeTouchUntil = 0;
    }
    return hal_touch_read(touchCfg(), p);
}

void InputHandler(void) {
    static UltraContact contact;
    static uint8_t lastRotation = ROTATION;
    const uint8_t rotation = tft.getRotation();
    if (lastRotation != rotation) {
        contact.cancel(); // no tap or swipe across coordinate systems
        lastRotation = rotation;
    }
    // eigen Build 13. POWER (upper, PMU) short: watch face, never a stop.
    // BOOT (lower, GPIO0): short = back on release, held 2 s = stop the
    // running tool that was active when the press began. Held at startup or
    // pressed while dark: ignored until released.
    extern void ultraRequestHome();
    extern void ultraToggleHome();
    extern bool ultraSessionHit(int,int);
    extern bool ultraRinging();
    extern void ultraSilence();
    static bool sampled=false, stable=false, armed=false, consumed=false, stopSent=false;
    static uint32_t edge=0, pressAt=0, target=0;
    const uint32_t now=millis();
    const bool low=digitalRead(BOOT_BTN)==LOW;
    if(low!=sampled){ sampled=low; edge=now; }
    if(now-edge>=24){
        if(!sampled) armed=true;
        if(stable!=sampled){
            stable=sampled;
            if(stable){ // pressed
                pressAt=now; stopSent=false;
                consumed=!armed;
                previousMillis=now;
                if(!consumed && ultraRinging()){ultraSilence();consumed=true;}
                if(!consumed && (isScreenOff || isSleeping)){wakeUpScreen();consumed=true;}
                else if(!consumed && dimmer) wakeUpScreen();
                target=consumed?0:ultraToolInstance();
            } else if(armed){ // released
                const uint32_t held=now-pressAt;
                if(!consumed && !stopSent){
                    if(held<400){
                        if(target==ultraToolInstance() && !ultraBack()){EscPress=true;AnyKeyPress=true;}
                    } else ultraHoldProgress(-1); // released early: cancel, no late back
                }
                consumed=false; target=0;
            }
        }
    }
    if(stable && armed && !consumed && !stopSent && target){
        const uint32_t held=now-pressAt;
        if(held>=2000){
            stopSent=true;
            ultraRequestStop(target);
        } else if(held>=400) ultraHoldProgress(int((held-400)*1000/1600));
    }
    if(takePowerHome()){
        contact.cancel();
        previousMillis=now;
        const bool wasResting = isSleeping || isScreenOff; // dimmed counts as awake (13e R7)
        if(!isSleeping) wakeUpScreen();
        // First press from a dark screen only wakes to the face; once visible
        // (also dimmed), POWER toggles between the watch face and the running tool.
        if(wasResting) ultraRequestHome();
        else ultraToggleHome();
        return;
    }
    if(low){ contact.cancel(); return; }
    // Keep ownership of a finger until release even if a stop, alarm or
    // completed action changes the visible layer in the middle of a press.
    static bool touching=false, stopZone=false, consumedTouch=false;
    static BruceTouchPoint first{},last{};
    static uint32_t lostAt=0,downAt=0,forId=0;
    static int layer=0,swipe=0;
    if(ultraOverlayBusy() || touching){
        extern void ultraStopHint();
        BruceTouchPoint p{};
        const bool down=ultraTouchRead(p);
        contact.cancel();
        // A tool maps Back on touch-down. Finish that contact here so the
        // same finger cannot also activate the newly exposed module tile.
        if(contact.active){contact.update(down,p,now);return;}
        if(down){
            if(!touching){
                touching=true; first=p; downAt=now; previousMillis=now;
                layer=ultraLayer(); forId=ultraToolInstance(); swipe=0;
                consumedTouch=dimmer || isScreenOff || (!forId && !(layer==1 && ultraInApp())) || layer==2;
                if(dimmer || isScreenOff) ultraGlanceWake();
                stopZone=!consumedTouch && layer>=LiveUI::modules &&
                    LiveUI::slot(tftWidth,tftHeight,p.x,p.y)==0;
            }
            lostAt=0; last=p;
            int dx=last.x-first.x,dy=last.y-first.y;
            if(!swipe && max(abs(dx),abs(dy))>=38){
                swipe=(abs(dx)>abs(dy)?dx:dy)<0?1:-1;
            }
            if(forId!=ultraToolInstance() || layer!=ultraLayer()) consumedTouch=true;
            if(stopZone && (swipe || consumedTouch || LiveUI::slot(tftWidth,tftHeight,p.x,p.y)!=0)){
                ultraHoldProgress(-1); stopZone=false; consumedTouch=true;
            }
            if(stopZone && !consumedTouch){
                const uint32_t held=now-downAt;
                previousMillis=now;
                if(held>=1200){consumedTouch=true;stopZone=false;ultraRequestStop(forId);}
                else if(held>=250) ultraHoldProgress(int((held-250)*1000/950));
            }
            return;
        }
        if(!touching)return;
        if(!lostAt){lostAt=now;return;}
        if(now-lostAt<30)return;
        touching=false;lostAt=0;
        if(consumedTouch || layer!=ultraLayer() || forId!=ultraToolInstance())return;
        if(stopZone){ultraHoldProgress(-1);ultraStopHint();return;}
        if(layer==1 && !swipe && ultraSessionHit(first.x,first.y)){
            ultraHapticTick();ultraOverlayOpen();
        }else if(ultraMenuGesture(forId,layer,first.x,first.y,swipe))ultraHapticTick();
        return;
    }
    BruceTouchPoint p{};
    const bool down = ultraTouchRead(p);
    contact.update(down, p, millis());
    extern void ultraSubContact(bool down, int x, int y, bool usable, bool awake);
    ultraSubContact(down,p.x,p.y,!contact.cancelled && !contact.direction,!contact.cancelled);

}

/*********************************************************************
** Function: powerOff
** Turns the device off (PMU shutdown; BOOT wakes it back up)
**********************************************************************/
namespace UltraMC { void stop(); }
void powerOff() {
    UltraMC::stop(); // saves contacts, puts the radio to sleep
    const uint8_t expands[] = {EXPANDS_DRV_EN, EXPANDS_DISP_EN};
    for (auto pin : expands) {
        xio.digitalWrite(pin, LOW);
        delay(1);
    }
    PPM.shutdown();

    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, LOW);
    delay(200);
    esp_deep_sleep_start();
}

/***************************************************************************************
** Function name: isCharging()
** Description:   Determines if the device is charging
***************************************************************************************/
bool isCharging() {
    inputLock();
    const bool charging = PPM.isCharging();
    inputUnlock();
    return charging;
}

/*********************************************************************
** Function: _setup_codec_speaker
** location: modules/others/audio.cpp
** No codec IC: the MAX98357A amp follows the I2S bus directly
**********************************************************************/
void _setup_codec_speaker(bool enable) {}

/*********************************************************************
** Function: _setup_codec_mic
** location: modules/others/mic.cpp
** No codec IC: the T3902 PDM mic follows the I2S peripheral directly
**********************************************************************/
void _setup_codec_mic(bool enable) {}
