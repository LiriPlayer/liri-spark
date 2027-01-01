#include "core/main_menu.h"
#if __has_include(<ultra_ui.h>)
#include "core/ultra_menu_state.h"
#endif
#include <globals.h>

#include "core/bus_HAL.h"
#include "core/powerSave.h"
#include "core/ram_profile.h"
#include "core/serial_commands/cli.h"
#include "core/utils.h"
#include "current_year.h"
#include "esp32-hal-psram.h"
#include "esp_heap_caps.h"
#include "esp_task_wdt.h"
#include "esp_wifi.h"
#include <functional>
#include <string>
#include <vector>
// Native RF decoding runs beneath the menu callbacks on loopTask. The default
// 8 KiB stack overflows on the full protocol path (including RAW fallback).
// Keep the smaller framework default on Lite builds without stream codecs.
#if !defined(LITE_VERSION)
SET_LOOP_TASK_STACK_SIZE(16 * 1024);
#endif

io_expander ioExpander;
BruceConfig bruceConfig;
BruceConfigPins bruceConfigPins;

SerialCli serialCli;
USBSerial USBserial;
SerialDevice *serialDevice = &USBserial;

StartupApp startupApp;
String startupAppJSInterpreterFile = "";

MainMenu mainMenu;
#ifndef VSPI
#define VSPI FSPI
#endif
#ifdef USE_HSPI_PORT
// The display owns HSPI (SPIClass() defaults to HSPI): mounting the SD on it would re-route the
// HSPI MISO input to the SD card's pin and break every device that shares the display MISO
// (e.g. the XPT2046 touchscreen).
SPIClass sdcardSPI(VSPI);
// SPIClass sdcardSPI;
SPIClass AUX_SPI(VSPI);
#else
// sdcardSPI and AUX_SPI must live on different SPI hosts: SPIClass's default constructor and
// AUX_SPI(HSPI) both resolve to the same host, so once sdcardSPI has claimed it, calling
// AUX_SPI.begin() on other pins (e.g. a shared XPT2046 touch bus) succeeds but never actually
// reroutes that host's GPIO matrix -- every AUX_SPI consumer ends up talking over the SD card's
// pins instead. Confirmed on the T-HMI: its shared touch bus read only 0x1FFF (floating) through
// AUX_SPI while the exact same pins, driven bit-banged, answered the XPT2046 correctly.
SPIClass sdcardSPI(VSPI);
SPIClass AUX_SPI(HSPI);
#endif

// Navigation Variables
volatile bool NextPress = false;
volatile bool PrevPress = false;
volatile bool UpPress = false;
volatile bool DownPress = false;
volatile bool SelPress = false;
volatile bool EscPress = false;
volatile bool AnyKeyPress = false;
volatile bool NextPagePress = false;
volatile bool PrevPagePress = false;
volatile bool LongPress = false;
volatile bool SerialCmdPress = false;
volatile int forceMenuOption = -1;
volatile uint8_t menuOptionType = 0;
String menuOptionLabel = "";
#ifdef HAS_ENCODER_LED
volatile int EncoderLedChange = 0;
#endif

BruceTouchPoint touchPoint;
volatile bool touchZoneOutsideFooterEnabled = true;

keyStroke KeyStroke;

volatile int32_t RotaryNetSteps = 0;

TaskHandle_t xHandle;
#if __has_include(<ultra_ui.h>)
#include "core/ultra_stop.inc"
#else
static constexpr bool ultraResume=false;
#endif
void __attribute__((weak)) taskInputHandler(void *parameter) {
    auto timer = millis();
    while (true) {
#if __has_include(<ultra_ui.h>)
        ultraService();
#endif
        checkPowerSaveTime();
        // Sometimes this task run 2 or more times before looptask,
        // and navigation gets stuck, the idea here is run the input detection
        // if AnyKeyPress is false, or rerun if it was not renewed within 75ms (arbitrary)
        // because AnyKeyPress will be true if didn´t passed through a check(bool var)
        #if __has_include(<ultra_ui.h>)
        if (!AnyKeyPress || millis() - timer > (EscPress || SerialCmdPress ? 320 : 85))
#else
        if (!AnyKeyPress || millis() - timer > 75)
#endif
        {
            // Held across the whole update so consumers never observe a half-written state
            inputLock();
            NextPress = false;
            PrevPress = false;
            UpPress = false;
            DownPress = false;
            SelPress = false;
            EscPress = false;
            AnyKeyPress = false;
            SerialCmdPress = false;
            NextPagePress = false;
            PrevPagePress = false;
            touchPoint.pressed = false;
            touchPoint.Clear();
            checkAndRecoverSysI2CBus();
            InputHandler();
            inputUnlock();
            timer = millis();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
// Public Globals Variables
unsigned long previousMillis = millis();
int prog_handler; // 0 - Flash, 1 - LittleFS, 3 - Download
String cachedPassword = "";
int8_t interpreter_state = -1;
bool sdcardMounted = false;
bool gpsConnected = false;

// wifi globals
// TODO put in a namespace
bool wifiConnected = false;
bool isWebUIActive = false;
String wifiIP;

bool BLEConnected = false;
bool returnToMenu;
bool isSleeping = false;
bool isScreenOff = false;
bool dimmer = false;
char timeStr[16];
time_t localTime;
struct tm *timeInfo;
#if defined(HAS_RTC)
#if defined(HAS_RTC_PCF85063A)
pcf85063_RTC _rtc;
#else
cplus_RTC _rtc;
#endif
RTC_TimeTypeDef _time;
RTC_DateTypeDef _date;
bool clock_set = true;
#else
ESP32Time rtc;
bool clock_set = false;
#endif

std::vector<Option> options;
// Protected global variables
tft_logger tft = tft_logger(); // Invoke custom library
tft_sprite sprite = tft_sprite(&tft);
tft_sprite draw = tft_sprite(&tft);
volatile int tftWidth = TFT_HEIGHT;
#ifdef HAS_TOUCH
volatile int tftHeight = TFT_WIDTH - TOUCH_FOOTER_HEIGHT; // reserved to draw the TouchFooter(), were the btns
                                                          // are being read in touch devices.
#else
volatile int tftHeight = TFT_WIDTH;
#endif

#include "core/bus_HAL.h"
#include "core/display.h"
#include "core/epaper.h"
#include "core/led_control.h"
#include "core/mykeyboard.h"
#include "core/sd_functions.h"
#include "core/serialcmds.h"
#include "core/settings.h"
#include "core/wifi/webInterface.h"
#include "core/wifi/wifi_common.h"
#include "modules/bjs_interpreter/interpreter.h" // for JavaScript interpreter
#include "modules/others/audio.h"                // for playAudioFile
#include "modules/rf/rf_utils.h"                 // for initCC1101once
#include <Wire.h>

/*********************************************************************
 **  Function: begin_storage
 **  Config LittleFS and SD storage
 *********************************************************************/
#if __has_include(<ultra_ui.h>)
#include "core/ultra_storage.h"
#include <Preferences.h>
#include "modules/lora/ultra_meshcore.h"
#endif
void begin_storage() {
#if __has_include(<ultra_ui.h>)
    bool mounted=setupLittleFS();
    {   // "fsOk" is set once the storage was mounted. The install file clears it, so only a new installation formats.
        Preferences mark;
        if(mark.begin("liriFs",false)){
            if(!mounted && !mark.getBool("fsOk",false)){
                Serial.println("[UltraFS] new installation, formatting");
                mounted=LittleFS.format() && setupLittleFS();
            }
            if(mounted && !mark.getBool("fsOk",false)) mark.putBool("fsOk",true);
            mark.end();
        }
    }
    RAM_LOG("after LittleFS");
    const bool card=setupSdCard();
    if(!mounted) {
        Serial.println("[UltraFS] mount failed, defaults in RAM");
        return;
    }
    bruceConfig.fromFile(false);
    bruceConfigPins.fromFile(false);
    UltraStorage::ensureLift(card);
#else
    if (!setupLittleFS()) {
        LittleFS.format();
        setupLittleFS();
    }
    RAM_LOG("after LittleFS");
    bool checkFS = setupSdCard();
    bruceConfig.fromFile(checkFS);
    bruceConfigPins.fromFile(checkFS);
#endif
}

/*********************************************************************
 **  Function: _setup_gpio()
 **  Sets up a weak (empty) function to be replaced by /ports/* /interface.h
 *********************************************************************/
void _setup_gpio() __attribute__((weak));
void _setup_gpio() {}

/*********************************************************************
 **  Function: _post_setup_gpio()
 **  Sets up a weak (empty) function to be replaced by /ports/* /interface.h
 *********************************************************************/
void _post_setup_gpio() __attribute__((weak));
void _post_setup_gpio() {}

/*********************************************************************
 **  Function: _pre_storage_gpio()
 **  Sets up a weak (empty) function for board fixes that must run
 **  after the first TFT access and before storage is mounted.
 *********************************************************************/
void _pre_storage_gpio() __attribute__((weak));
void _pre_storage_gpio() {}

/*********************************************************************
 **  Function: _late_setup_gpio()
 **  Sets up a weak (empty) function for board fixes that must run
 **  Runs right before animation
 *********************************************************************/
void _late_setup_gpio() __attribute__((weak));
void _late_setup_gpio() {}

/*********************************************************************
 **  Function: setup_gpio
 **  Setup GPIO pins
 *********************************************************************/
void setup_gpio() {

    // init setup from /ports/*/interface.h
    _setup_gpio();

    // Freeze the board's generic wiring so post-storage hooks can tell their own defaults
    // apart from values loaded from /brucePins.conf (see applyBoardDefault() in configPins.h).
    brucePinsSetupDefaults = bruceConfigPins;

    // IO expander (AW9523/PCA9555: Smoochiee, Reaper, T-Lora Pager, Mako, Pebble) switching GPS,
    // MIC, Vibro, CC1101 RX/TX, NFC... powerlines. It is an onboard peripheral, so it lives on the
    // sys_i2c bus each board registers in _setup_gpio() via setSysI2CBus(); &Wire only for a board
    // that never declared sys_i2c.
    bool hasSysI2C = bruceConfigPins.sys_i2c.sda >= 0 && bruceConfigPins.sys_i2c.scl >= 0;
    ioExpander.init(IO_EXPANDER_ADDRESS, hasSysI2C ? getSysI2CBus() : &Wire);

#if !__has_include(<ultra_ui.h>)
    initCC1101once(acquireSPIBus(
        bruceConfigPins.CC1101_bus.sck, bruceConfigPins.CC1101_bus.miso, bruceConfigPins.CC1101_bus.mosi
    ));
#endif
    // acquireSPIBus() returns nullptr when these pins have no hardware controller left (e.g.
    // ARDUINO_M5STICK_C_PLUS and others that don't share SPI with the display/SD/aux bus);
    // initCC1101once(NULL) lets the driver fall back to managing the default SPI object itself.
}

/*********************************************************************
 **  Function: begin_tft
 **  Config tft
 *********************************************************************/
void begin_tft() {
    tft.setRotation(bruceConfigPins.rotation); // sometimes it misses the first command
    tft.invertDisplay(bruceConfig.colorInverted);
    tft.setRotation(bruceConfigPins.rotation);
    tftWidth = tft.width();
#ifdef HAS_TOUCH
    tftHeight = tft.height() - TOUCH_FOOTER_HEIGHT;
#else
    tftHeight = tft.height();
#endif
    resetTftDisplay();
    setBrightness(bruceConfig.bright, false);
}

/*********************************************************************
 **  Function: boot_screen
 **  Draw boot screen
 *********************************************************************/
#if __has_include(<ultra_ui.h>)
#include "core/liri_logo.h"
extern void ultraText(const String &, int, int, int, uint16_t, uint16_t);
extern int ultraTextWidth(const String &);
#if defined(USE_CANVAS)
// Colour self-test for images: finds the framebuffer slot of a screen pixel
// with a marker (the canvas is stored rotated), so the boot log shows whether
// pushImage/JPEG pixels arrive with the right byte order.
static uint16_t *liriFb() {
    auto *cv = static_cast<Arduino_Canvas *>(tft.native());
    return cv ? cv->getFramebuffer() : nullptr;
}
static int liriFbIndex(int x, int y) {
    uint16_t *fb = liriFb();
    if (!fb) return -1;
    const uint16_t marker = 0x1234;
    tft.drawPixel(x, y, marker);
    int hit = -1;
    for (int i = 0, n = tftWidth * tftHeight; i < n; ++i) {
        if (fb[i] != marker) continue;
        if (hit >= 0) { hit = -1; break; }
        hit = i;
    }
    tft.drawPixel(x, y, TFT_BLACK);
    return hit;
}
static bool liriNear(uint16_t a, uint16_t b) {
    return abs((a >> 11) - (b >> 11)) <= 2 && abs(((a >> 5) & 63) - ((b >> 5) & 63)) <= 4 &&
           abs((a & 31) - (b & 31)) <= 2;
}
#endif
// Liri Spark start screen: own JPG from /LiriSpark/start (P2) or the built-in
// Lirifee with "Liri Spark Watch"; the Bruce credit is on the About page.
extern bool ultraPicStart(int, int);
static void liri_boot_screen() {
    if (ultraPicStart(tftWidth, tft.height())) {
        Serial.println("[Liri] boot screen");
        return;
    }
    tft.fillScreen(TFT_BLACK);
    // One JPEG holds fairy, L and "Liri Spark Watch" (start screen A), centred on the whole panel.
    const int feeX = (tftWidth - LIRI_START_W) / 2;
    const int y = max(0, (tft.height() - LIRI_START_H) / 2);
#if defined(USE_CANVAS)
    const auto &ref = liri_start_ref;
    int refIdx[4];
    for (int i = 0; i < 4; ++i) refIdx[i] = liriFbIndex(feeX + ref[i][0], y + ref[i][1]);
    const int t = liriFbIndex(5, 5);
    String res = "?";
    if (t >= 0) {
        const bool swap0 = tft.getSwapBytes();
        static const uint16_t nativeRed = 0xF800, panelRed = 0x00F8; // panel order = big-endian bytes
        tft.setSwapBytes(true);
        tft.pushImage(5, 5, 1, 1, &nativeRed);
        const uint16_t a = liriFb()[t];
        tft.setSwapBytes(false);
        tft.pushImage(5, 5, 1, 1, &panelRed);
        const uint16_t b = liriFb()[t];
        tft.setSwapBytes(swap0);
        tft.drawPixel(5, 5, TFT_BLACK);
        res = String(a == 0xF800 ? "native ok" : "native FAIL") + (b == 0xF800 ? ", panel ok" : ", panel FAIL");
    }
#endif
    if (!showJpeg(liri_start_jpg, sizeof(liri_start_jpg), feeX, y, false)) Serial.println("[Liri] fee jpg failed");
#if defined(USE_CANVAS)
    int ok = 0;
    String vals;
    for (int i = 0; i < 4; ++i) {
        const uint16_t got = refIdx[i] >= 0 ? liriFb()[refIdx[i]] : 0;
        if (refIdx[i] >= 0 && liriNear(got, ref[i][2])) ++ok;
        vals += " " + String(got, HEX) + "/" + String(ref[i][2], HEX);
    }
    Serial.printf("[Liri] colour test: %s, jpeg %d/4 ok (got/want%s)\n", res.c_str(), ok, vals.c_str());
#endif
    Serial.println("[Liri] boot screen");
}
#endif
void boot_screen() {
#if __has_include(<ultra_ui.h>)
    liri_boot_screen();
    return;
#endif
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FM);
    tft.drawPixel(0, 0, bruceConfig.bgColor);
    tft.drawCentreString("Bruce", tftWidth / 2, 10, 1);
    tft.setTextSize(FP);
    tft.drawCentreString(BRUCE_VERSION, tftWidth / 2, 25, 1);
    tft.setTextSize(FM);
    tft.drawCentreString(
        "PREDATORY FIRMWARE", tftWidth / 2, tftHeight + 2, 1
    ); // will draw outside the screen on non touch devices
}

/*********************************************************************
 **  Function: boot_screen_anim
 **  Draw boot screen
 *********************************************************************/
void boot_screen_anim() {
    boot_screen();
    int i = millis();
    // checks for boot.jpg in SD and LittleFS for customization
    int boot_img = 0;
    bool drawn = false;
    if (sdcardMounted) {
        if (SD.exists("/boot.jpg")) boot_img = 1;
        else if (SD.exists("/boot.gif")) boot_img = 3;
    }
    if (boot_img == 0 && LittleFS.exists("/boot.jpg")) boot_img = 2;
    else if (boot_img == 0 && LittleFS.exists("/boot.gif")) boot_img = 4;
    if (bruceConfig.theme.boot_img) boot_img = 5; // override others
#if __has_include(<ultra_ui.h>)
    // Without a custom image the Liri screen stays; Bruce's animation would overwrite it.
    const bool liri = boot_img == 0;
    if (liri) drawn = true;
#else
    const bool liri = false;
#endif

    tft.drawPixel(0, 0, 0);       // Forces back communication with TFT, to avoid ghosting
                                  // Start image loop
    // 27.12.2026 N3: the plain Liri screen blocked the menu for 7 s; own boot images keep their time.
    const int shown = liri ? 2000 : 7000;
    while (millis() < i + shown) {
        if ((millis() - i > 2000) && !drawn) {
            tft.fillRect(0, 45, tftWidth, tftHeight - 45, bruceConfig.bgColor);
            if (boot_img > 0 && !drawn) {
                tft.fillScreen(bruceConfig.bgColor);
                if (boot_img == 5) {
                    drawImg(
                        *bruceConfig.themeFS(),
                        bruceConfig.getThemeItemImg(bruceConfig.theme.paths.boot_img),
                        0,
                        0,
                        true,
                        3600
                    );
                    Serial.println("Image from SD theme");
                } else if (boot_img == 1) {
                    drawImg(SD, "/boot.jpg", 0, 0, true);
                    Serial.println("Image from SD");
                } else if (boot_img == 2) {
                    drawImg(LittleFS, "/boot.jpg", 0, 0, true);
                    Serial.println("Image from LittleFS");
                } else if (boot_img == 3) {
                    drawImg(SD, "/boot.gif", 0, 0, true, 3600);
                    Serial.println("Image from SD");
                } else if (boot_img == 4) {
                    drawImg(LittleFS, "/boot.gif", 0, 0, true, 3600);
                    Serial.println("Image from LittleFS");
                }
                tft.drawPixel(0, 0, 0); // Forces back communication with TFT, to avoid ghosting
            }
            drawn = true;
        }
#if !defined(LITE_VERSION)
        if (!liri) {
        if (!boot_img && (millis() - i > 2200) && (millis() - i) < 2700)
            tft.drawRect(2 * tftWidth / 3, tftHeight / 2, 2, 2, bruceConfig.priColor);
        if (!boot_img && (millis() - i > 2700) && (millis() - i) < 2900)
            tft.fillRect(0, 45, tftWidth, tftHeight - 45, bruceConfig.bgColor);
        if (!boot_img && (millis() - i > 2900) && (millis() - i) < 3400)
            tft.drawXBitmap(
                2 * tftWidth / 3 - 30,
                5 + tftHeight / 2,
                bruce_small_bits,
                bruce_small_width,
                bruce_small_height,
                bruceConfig.bgColor,
                bruceConfig.priColor
            );
        if (!boot_img && (millis() - i > 3400) && (millis() - i) < 3600) tft.fillScreen(bruceConfig.bgColor);
        if (!boot_img && (millis() - i > 3600))
            tft.drawXBitmap(
                (tftWidth - 238) / 2,
                (tftHeight - 133) / 2,
                bits,
                bits_width,
                bits_height,
                bruceConfig.bgColor,
                bruceConfig.priColor
            );
        }
#endif
        if (check(AnyKeyPress)) // If any key or M5 key is pressed, it'll jump the boot screen
        {
            tft.fillScreen(bruceConfig.bgColor);
            delay(10);
            return;
        }
    }

    // Clear splashscreen
    tft.fillScreen(bruceConfig.bgColor);
}

/*********************************************************************
 **  Function: init_clock
 **  Clock initialisation for propper display in menu
 *********************************************************************/
void init_clock() {
#if defined(HAS_RTC)
    _rtc.begin();
#if defined(HAS_RTC_BM8563)
    _rtc.GetBm8563Time();
#endif
#if defined(HAS_RTC_PCF85063A)
    _rtc.GetPcf85063Time();
#endif
    _rtc.GetTime(&_time);
    _rtc.GetDate(&_date);

    struct tm timeinfo = {};
    timeinfo.tm_sec = _time.Seconds;
    timeinfo.tm_min = _time.Minutes;
    timeinfo.tm_hour = _time.Hours;
    timeinfo.tm_mday = _date.Date;
    timeinfo.tm_mon = _date.Month > 0 ? _date.Month - 1 : 0;
    timeinfo.tm_year = _date.Year >= 1900 ? _date.Year - 1900 : 0;
    time_t epoch = mktime(&timeinfo);
    struct timeval tv = {.tv_sec = epoch};
    settimeofday(&tv, nullptr);
#else
    struct tm timeinfo = {};
    timeinfo.tm_year = CURRENT_YEAR - 1900;
    timeinfo.tm_mon = 0x05;
    timeinfo.tm_mday = 0x14;
    time_t epoch = mktime(&timeinfo);
    rtc.setTime(epoch);
    clock_set = true;
    struct timeval tv = {.tv_sec = epoch};
    settimeofday(&tv, nullptr);
    restorePersistedClock(); // override the default with the last-saved time (NVS) + start periodic save
#endif
}

/*********************************************************************
 **  Function: init_led
 **  Led initialisation
 *********************************************************************/
void init_led() {
#ifdef HAS_RGB_LED
    beginLed();
#if defined(BRUCE_LED_MASTER_TOGGLE)
    // Reaper: the rear red LED rail follows its own toggle (independent of the
    // WS2812 chain); this runs after ioExpander.init() lit it.
    applyBackLed(bruceConfig.backLedEnabled);
#endif
#endif
}

/*********************************************************************
 **  Function: startup_sound
 **  Play sound or tone depending on device hardware
 *********************************************************************/
void startup_sound() {
    if (bruceConfig.soundEnabled == 0) return; // if sound is disabled, do not play sound
#if !defined(LITE_VERSION)
#if defined(HAS_SPEAKER)
    // play a boot sound
    if (bruceConfig.theme.boot_sound) {
        playAudioFile(bruceConfig.themeFS(), bruceConfig.getThemeItemImg(bruceConfig.theme.paths.boot_sound));
    } else if (SD.exists("/boot.wav")) {
        playAudioFile(&SD, "/boot.wav");
    } else if (LittleFS.exists("/boot.wav")) {
        playAudioFile(&LittleFS, "/boot.wav");
    }
#else
    // Bip M5 just because it can. Does not bip if splashscreen is bypassed.
    // _tone() is a no-op while no buzzer pin is configured.
    _tone(5000, 50);
    delay(200);
    _tone(5000, 50);
    /*  2fix: menu infinite loop */
#endif
#endif
}

#if __has_include(<ultra_ui.h>)
#include "core/ultra_time.h"
#include <Preferences.h>
// B7: why did the watch start? Unexpected reasons stay in NVS (ultra-ui/bootLog, last 6), "nav boot" prints them.
void ultraBootReason(bool store){
    static const char *const names[]={"unbekannt","Einschalten","Pin","Software","Absturz","INT-Waechter","Task-Waechter","Waechter","Tiefschlaf","Unterspannung","SDIO","USB","JTAG","eFuse","Spannungssprung","CPU-Sperre"};
    const int r=(int)esp_reset_reason();
    const char *n=r>=0 && r<(int)(sizeof(names)/sizeof(*names))?names[r]:"?";
    Preferences p;
    if(!p.begin("ultra-ui",false)){Serial.printf("[Boot] %s\n",n);return;}
    String log=p.isKey("bootLog")?p.getString("bootLog"):String();
    if(store && r!=ESP_RST_POWERON && r!=ESP_RST_USB && r!=ESP_RST_JTAG && r!=ESP_RST_SW && r!=ESP_RST_DEEPSLEEP){
        char at[16]="--";
        if(clock_set){const tm t=ultraLocal(_rtc.getTimeStruct());snprintf(at,sizeof(at),"%02d.%02d %02d:%02d",t.tm_mday,t.tm_mon+1,t.tm_hour,t.tm_min);}
        log=String(at)+" "+n+(log.length()?"; ":"")+log;
        int cut=-1;for(int i=0;i<6;i++){cut=log.indexOf(';',cut+1);if(cut<0)break;}
        if(cut>0)log=log.substring(0,cut);
        p.putString("bootLog",log);
    }
    p.end();
    Serial.printf("[Boot] %s | %s\n",n,log.c_str());
}
#endif

/*********************************************************************
 **  Function: setup
 **  Where the devices are started and variables set
 *********************************************************************/
void setup() {
#if __has_include(<ultra_ui.h>)
    Serial.setRxBufferSize(ULTRA_SERIAL_BUFFER);
    Serial.setTxBufferSize(SerialGuard::txSize);
    Serial.begin(ULTRA_CONSOLE_BAUD);
    ultraSerialGuardStart();
#else
    Serial.setRxBufferSize(SAFE_STACK_BUFFER_SIZE / 4);
    Serial.begin(115200);
#endif

    log_d("Total heap: %d", ESP.getHeapSize());
    log_d("Free heap: %d", ESP.getFreeHeap());
    bool psramStarted = psramInit();
#if __has_include(<ultra_ui.h>)
    { extern void ultraMemStart(); ultraMemStart(); }
#endif
    // Printed unconditionally (boards force CORE_DEBUG_LEVEL=1, so log_d is invisible).
    // If PSRAM fails to init, a PSRAM board effectively becomes a no-PSRAM board and
    // Wi-Fi + BLE cannot coexist. This one boot line makes that failure mode observable.
    Serial.printf(
        "[PSRAM] init=%d found=%d total=%u free=%u | internal free=%u largest=%u\n",
        psramStarted,
        psramFound(),
        (unsigned)ESP.getPsramSize(),
        (unsigned)ESP.getFreePsram(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)
    );
    Serial.flush();
#if __has_include(<ultra_ui.h>)
    // U27 (1): the first attachInterrupt() installs this service through the ipc task (1 KB stack).
    // Late, on a fragmented heap, that overflowed the stack (crash 27.12. 22:02 when NFC started).
    // attachInterrupt() accepts a service that is already installed.
    { extern void ultraCsiKeep(); ultraCsiKeep(); }
    extern esp_err_t ultraInstallIsrService(int flags);
    const esp_err_t isrService = ultraInstallIsrService((int)ARDUINO_ISR_FLAG);
    TaskHandle_t ipcTask = xTaskGetHandle(xPortGetCoreID() ? "ipc1" : "ipc0");
    Serial.printf(
        "[GPIO] isr service=%d ipc stack left=%u\n",
        (int)isrService,
        ipcTask ? (unsigned)uxTaskGetStackHighWaterMark(ipcTask) : 0U
    );
#endif

    RAM_LOG("setup-start");

    // declare variables
    prog_handler = 0;
    sdcardMounted = false;
    wifiConnected = false;
    BLEConnected = false;
    bruceConfig.bright = 100; // theres is no value yet
    bruceConfigPins.rotation = ROTATION;
    setup_gpio();

    tft.init();
#if __has_include(<ultra_ui.h>)
    canvasBackground(&bruceConfig.bgColor); // G1: no bare background between two screens
#endif
    tft.setRotation(bruceConfigPins.rotation);
    tft.fillScreen(TFT_BLACK);
    // bruceConfig is not read yet.. just to show something on screen due to long boot time
    tft.setTextColor(TFT_PURPLE, TFT_BLACK);
    tft.drawCentreString("Booting", tft.width() / 2, tft.height() / 2, 1);
    epaperStartRefreshTask(); // e-paper only: pushes the framebuffer to the glass (core/epaper.h)
    RAM_LOG("first-display-elem"); // first element drawn on screen

    _pre_storage_gpio();
    begin_storage();
    RAM_LOG("after-storage"); // bruceConfig/bruceConfigPins loaded from FS
    begin_tft();
    init_clock();
    init_led();
    RAM_LOG("after-tft-clock-led");

    options.reserve(20); // preallocate some options space to avoid fragmentation

    RAM_LOG("before-wifi-init"); // largest contiguous internal block here gates Wi-Fi/BLE

    // Set WiFi country to avoid warnings and ensure max power
    const wifi_country_t country = {
        .cc = "US",
        .schan = 1,
        .nchan = 14,
#ifdef CONFIG_ESP_PHY_MAX_TX_POWER
        .max_tx_power = CONFIG_ESP_PHY_MAX_TX_POWER, // 20
#endif
        .policy = WIFI_COUNTRY_POLICY_MANUAL
    };

    esp_wifi_set_max_tx_power(80); // 80 translates to 20dBm
    esp_wifi_set_country(&country);

    // Some GPIO Settings (such as CYD's brightness control must be set after tft and sdcard)
    _post_setup_gpio();
    // Some board interfaces initialize or reset the backlight in post-setup,
    // so re-apply the stored brightness after that stage completes.
    setBrightness(bruceConfig.bright, false);
    // end of post gpio begin

    inputLockInit();
#if defined(HAS_RESISTIVE_TOUCH)
    // Runs before the input task exists; asks for the calibration when nothing is stored in the NVS
    if (!loadTouchCalibration()) calibrateTouch();
#endif
    // This task keeps running all the time, will never stop
    xTaskCreate(
        taskInputHandler,              // Task function
        "InputHandler",                // Task Name
        INPUT_HANDLER_TASK_STACK_SIZE, // Stack size
        NULL,                          // Task parameters
        2,                             // Task priority (0 to 3), loopTask has priority 2.
        &xHandle                       // Task handle (not used)
    );
    _late_setup_gpio();
#if !defined(USE_DUMMY_TFT)
    bruceConfig.openThemeFile(bruceConfig.themeFS(), bruceConfig.themePath, false);
#if __has_include(<ultra_ui.h>)
    ultraResume=ultraBootMark==ultraHomeMark && esp_reset_reason()==ESP_RST_SW;
    ultraBootMark=0;
    if(ultraResume) Serial.println("[Home] radio autostart skipped");
    ultraBootReason(true);
    { extern void ultraToolColor(); ultraToolColor(); }
#endif
    if (!ultraResume && !bruceConfig.instantBoot) {
        boot_screen_anim();
        startup_sound();
    }
    if (!ultraResume && bruceConfig.wifiAtStartup) {
        log_i("Loading Wifi at Startup");
        xTaskCreate(
            wifiConnectTask,   // Task function
            "wifiConnectTask", // Task Name
            4096,              // Stack size
            NULL,              // Task parameters
            2,                 // Task priority (0 to 3), loopTask has priority 2.
            NULL               // Task handle (not used)
        );
    }
#endif
#if __has_include(<ultra_ui.h>)
    if (!ultraResume) UltraMC::autostart(); // MeshCore in the background, only if switched on
#endif
    //  start a task to handle serial commands while the webui is running
    startSerialCommandsHandlerTask(true);

    wakeUpScreen();
    if (!ultraResume && bruceConfig.startupApp != "" && !startupApp.startApp(bruceConfig.startupApp)) {
        bruceConfig.setStartupApp("");
    }

    RAM_LOG("setup-end");
}

/**********************************************************************
 **  Function: loop
 **  Main loop
 **********************************************************************/
#if !defined(USE_DUMMY_TFT)
void loop() {
#if !defined(LITE_VERSION) && !defined(DISABLE_INTERPRETER)
    if (interpreter_state > 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
        interpreter_state = 2;
        Serial.println("Entering interpreter...");
        while (interpreter_state > 0) { vTaskDelay(pdMS_TO_TICKS(500)); }
        if (interpreter_state == 0) {
            Serial.println("Interpreter put to background.");
        } else {
            Serial.println("Exiting interpreter...");
        }
        if (interpreter_state == -1) { interpreterTaskHandler = NULL; }
        previousMillis = millis(); // ensure that will not dim screen when get back to menu
#if __has_include(<ultra_ui.h>)
        const String back = ultraReturnTo;
        ultraReturnTo = "";
        if (interpreter_state == -1 && back.length() && !ultraStopping()) {
            for (auto *m : mainMenu.getItems()) {
                if (m->getName() != back) continue;
                canvasHoldFlush(400);
                tft.fillScreen(bruceConfig.bgColor);
                ultraRunModule(m);
                return;
            }
        }
#endif
    }
#endif
#if __has_include(<ultra_ui.h>)
    canvasHoldFlush(400); // 22.12.2026 user: kein Zwischenbild, altes Bild bleibt bis der neue Bildschirm steht
#endif
    tft.fillScreen(bruceConfig.bgColor);

#if defined(ENABLE_RAM_LOGGING)
    static bool ramLoggedFirstMenu = false;
    if (!ramLoggedFirstMenu) {
        RAM_LOG("first-mainMenu");
        ramLoggedFirstMenu = true;
    }
#endif

    mainMenu.begin();
    delay(1);
}
#else

void loop() {
    tft.setLogging();
    Serial.println(
        "\n"
        "██████  ██████  ██    ██  ██████ ███████ \n"
        "██   ██ ██   ██ ██    ██ ██      ██      \n"
        "██████  ██████  ██    ██ ██      █████   \n"
        "██   ██ ██   ██ ██    ██ ██      ██      \n"
        "██████  ██   ██  ██████   ██████ ███████ \n"
        "                                         \n"
        "         PREDATORY FIRMWARE\n\n"
        "Tips: Connect to the WebUI for better experience\n"
        "      Add your network by sending: wifi add ssid password\n\n"
        "At your command:"
    );

    // Enable navigation through webUI
    tft.fillScreen(bruceConfig.bgColor);
    mainMenu.begin();
    vTaskDelay(10 / portTICK_PERIOD_MS);
}
#endif
