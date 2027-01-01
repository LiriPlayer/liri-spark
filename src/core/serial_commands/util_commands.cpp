#include "util_commands.h"
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include "core/bus_HAL.h"
#include "core/main_menu.h"
#include "core/sd_functions.h"
#include "core/utils.h" // to return optionsJSON
#include "core/wifi/webInterface.h"
#include "core/wifi/wifi_common.h" //to return MAC addr
#include "hal/power/gauge.h"
#include "modules/badusb_ble/ducky_typer.h"
#include <globals.h>
#if __has_include(<ultra_ui.h>)
#include "core/ultra_menu_state.h"
#include "core/ultra_time.h"
#endif

uint32_t batteryCallback(cmd *c) {
    int percent = getBattery();
    String out = "[BAT] " + String(percent) + "% charging=" + String(hal_gauge_is_charging() ? 1 : 0);
#ifdef ANALOG_BAT_PIN
#ifndef ANALOG_BAT_MULTIPLIER
#define ANALOG_BAT_MULTIPLIER 2.0f
#endif
    uint32_t adcMv = analogReadMilliVolts(ANALOG_BAT_PIN);
    out += " adc=" + String(adcMv) + "mV batt~" + String((uint32_t)(adcMv * ANALOG_BAT_MULTIPLIER)) + "mV";
#endif
    serialDevice->println(out);
    return true;
}

uint32_t uptimeCallback(cmd *c) {
    // https://github.com/espressif/arduino-esp32/blob/66c9c0b1a6a36b85d27cdac0fb52098368de1a09/libraries/WebServer/examples/AdvancedWebServer/AdvancedWebServer.ino#L64

    int sec = millis() / 1000;
    int hr = sec / 3600;
    int min = (sec / 60) % 60;
    sec = sec % 60;
    char temp[400];
    snprintf(temp, 400, "Uptime: %02d:%02d:%02d", hr, min, sec);
    serialDevice->println(temp);
    return true;
}

uint32_t dateCallback(cmd *c) {
    if (!clock_set) {
        serialDevice->println("Clock not set");
        return false;
    }

    serialDevice->print("Current time: ");
#if !defined(HAS_RTC)
    serialDevice->println(rtc.getDateTime());
    // serialDevice->println(rtc.getTime("%A, %B %d %Y %H:%M:%S"));
#else
#if __has_include(<ultra_ui.h>)
    auto now=ultraLocal(_rtc.getTimeStruct());
    serialDevice->printf("%02d %02d %04d %02d:%02d:%02d\n",now.tm_mon+1,now.tm_mday,now.tm_year+1900,now.tm_hour,now.tm_min,now.tm_sec);
#else
    _rtc.begin();
    _rtc.GetTime(&_time);
    _rtc.GetDate(&_date);
    char stimeStr[100] = {0};
    snprintf(
        stimeStr,
        sizeof(stimeStr),
        "%02d %02d %04d %02d:%02d:%02d",
        _date.Month,
        _date.Date,
        _date.Year,
        _time.Hours,
        _time.Minutes,
        _time.Seconds
    );
    serialDevice->println(stimeStr);
#endif
#endif

    return true;
}

uint32_t i2cCallback(cmd *c) {
    // scan for connected i2c modules
    // derived from https://learn.adafruit.com/scanning-i2c-addresses/arduino
    // Scans sys_i2c and i2c_bus (once when they share pins), tagging each hit with its bus.
    serialDevice->println("Scanning...");
    int nDevices = i2cScanAll(
        [](I2CBusId bus, uint8_t address, void *) {
            serialDevice->print("I2C device found at address 0x");
            if (address < 16) serialDevice->print("0");
            serialDevice->print(address, HEX);
            serialDevice->println(" (" + i2cBusLabel(bus) + ")");
        },
        nullptr
    );

    if (nDevices < 0) {
        serialDevice->println("No I2C bus configured");
        return false;
    }
    if (nDevices == 0) {
        serialDevice->println("No I2C devices found");
        return false;
    }

    return true;
}

uint32_t freeCallback(cmd *c) {
    serialDevice->print("Total heap: ");
    serialDevice->println(ESP.getHeapSize());
    serialDevice->print("Free heap: ");
    serialDevice->println(ESP.getFreeHeap());

    if (psramFound()) {
        serialDevice->print("Total PSRAM: ");
        serialDevice->println(ESP.getPsramSize());
        serialDevice->print("Free PSRAM: ");
        serialDevice->println(ESP.getFreePsram());
    }

    return true;
}

uint32_t infoCallback(cmd *c) {
    serialDevice->print("Bruce v");
    serialDevice->println(BRUCE_VERSION);
    serialDevice->println(GIT_COMMIT_HASH);
    serialDevice->print("SDK: ");
    serialDevice->println(ESP.getSdkVersion());
    serialDevice->println("MAC addr: " + String(WiFi.macAddress()));
    // https://github.com/espressif/arduino-esp32/blob/master/libraries/ESP32/examples/ChipID/GetChipID/GetChipID.ino
    // serialDevice->printf("Chip is %s (revision v%d)\n", ESP.getChipModel(), ESP.getChipRevision());
    // serialDevice->printf("Detected flash size: %d\n", ESP.getFlashChipSize());
    // serialDevice->printf("This chip has %d cores\n", ESP.getChipCores());
    // serialDevice->printf("CPU Freq is %d\n", ESP.getCpuFreqMHz());
    // Features: WiFi, BLE, Embedded Flash 8MB (GD)
    // Crystal is 40MHz
    // MAC: 24:58:7c:5b:24:5c

    if (wifiConnected) {
        serialDevice->println("Wifi: connected");
        serialDevice->println("Ip: " + wifiIP); // read global var
    } else {
        serialDevice->println("Wifi: not connected");
    }

    serialDevice->println("Device: " + String(DEVICE_NAME));

    return true;
}

uint32_t helpCallback(cmd *c) {
    serialDevice->print("Bruce v");
    serialDevice->print(BRUCE_VERSION);
    serialDevice->print("\nThese shell commands are defined internally.\n");

    serialDevice->println("\nWiFi Commands:");
    serialDevice->println("  wifi off (Disconnects Wifi)");
    serialDevice->println(
        "  wifi on  (Connects to a known Wifi network. if there's no known network, starts in AP Mode)"
    );
    serialDevice->println("  wifi add \"SSID\" \"Password\" (adds a network to the list)");
    serialDevice->println("  arp - Starts Scan Hosts ARP Scanner");
    serialDevice->println("  listen   - Starts listening TCP default port");
    serialDevice->println("  sniffer - Starts Raw Sniffer");
    serialDevice->println("\nWebUI Commands:");
    serialDevice->println("  webui      - WebUI Webserver start");
    serialDevice->println("\nIR Commands:");
    serialDevice->println("  ir rx <timeout>      - Read an IR signal and print the dump on serialDevice->");
    serialDevice->println(
        "  ir rx raw <timeout>  - Read an IR signal in RAW mode and print the dump on serialDevice->"
    );
    serialDevice->println("  ir tx <protocol> <address> <decoded_value>  - Send a custom decoded IR signal.");
    serialDevice->println(
        "  ir tx_from_file <ir file path> [hide default UI true/false] - Send an IR signal saved in "
        "storage. Optionally hide the default UI."
    );

    serialDevice->println("\nRF Commands:");
    serialDevice->println(
        "  subghz rx <timeout>       - Read an RF signal and print the dump on serialDevice-> (alias: rf rx)"
    );
    serialDevice->println(
        "  subghz rx raw <timeout>   - Read an RF signal in RAW mode and print the dump on serialDevice-> "
        "(alias: "
        "rf rx raw)"
    );
    serialDevice->println(
        "  subghz tx <decoded_value> <frequency> <te> <count>  - Send a custom decoded RF signal. (alias: rf "
        "tx)"
    );
    serialDevice->println(
        "  subghz tx_from_file <sub file path> [hide default UI true/false] - Send an RF signal "
        "saved in storage. Optionally hide the default UI."
    );

    serialDevice->println("\nAudio Commands:");
    serialDevice->println("  music_player <audio file path>  - Play an audio file.");
    serialDevice->println("  tone <frequency> <duration>  - Play a single squarewave audio tone.");
    serialDevice->println("  say <text>   - Text-To-Speech (speaker required).");

    serialDevice->println("\nUI Commands:");
    serialDevice->println("  screen color rgb <r> <g> <b>  - Change the UI main color.");
    serialDevice->println("  screen color hex <RRGGBB>     - Change the UI main color.");
    serialDevice->println("  screen brightness <0-255>     - Change the screen backlight.");
    serialDevice->println("  clock                         - Show the clock UI.");

#ifdef HAS_RGB_LED
    serialDevice->println("\nRGB LED Commands:");
    serialDevice->println("  led <r/g/b> <0-255>      - Change a single channel of the RGB LED.");
    serialDevice->println("  led rgb <r> <g> <b>      - Change the RGB LED color.");
    serialDevice->println("  led hex <RRGGBB>         - Change the RGB LED color.");
    serialDevice->println("  led brightness <0-100>   - Change the RGB LED brightness.");
    serialDevice->println("  led effect <0-9>         - Change the RGB LED effect (0 = solid color).");
    serialDevice->println("  led off                  - Turn the RGB LED off.");
#endif

    serialDevice->println("\nPower Management:");
    serialDevice->println("  battery, bat              - Show battery percentage and charging state.");
    serialDevice->println("  power <off/reboot/sleep>  - General power management.");

    serialDevice->println("\nGPIO Commands:");
    serialDevice->println("  gpio mode <pin number> <0/1>  - Set GPIO pins mode (0=input, 1=output).");
    serialDevice->println("  gpio set <pin number> <0/1>   - Direct GPIO pins control (0=off, 1=on).");

    serialDevice->println("\nI2C and Storage:");
    serialDevice->println("  i2c scan                - Scan for modules connected to the I2C bus.");
    serialDevice->println(
        "  storage <list/remove/mkdir/rename/read/write/copy/md5/crc32> <file path>  - Common file "
        "management commands."
    );
    serialDevice->println("  ls - Same as storage list");

    serialDevice->println("\nSettings:");
    serialDevice->println("  settings                - View all the current settings.");
    serialDevice->println("  settings <name>         - View a single setting value.");
    serialDevice->println("  settings <name> <new value>  - Alter a single setting value.");
    serialDevice->println("  factory_reset           - Reset to default configuration.");

    return true;
}

void optionsList() {
#if __has_include(<ultra_ui.h>)
    auto view=ultraSnapshot();
    Serial.println("\nActual Menu: "+view.title);
    for(int i=0;i<int(view.labels.size());++i)
        Serial.println(String(i==view.active?">":" ")+String(i)+" - "+view.labels[i]);
#else
    int i = 0;
    Serial.println("\nActual Menu: " + menuOptionLabel);
    Serial.println("Options available: ");
    for (auto opt : options) {
        String txt = (opt.hovered ? ">" : " ") + String(i) + " - " + opt.label;
        Serial.println(txt);
        i++;
    }
#endif
}

#if __has_include(<ultra_ui.h>) && defined(USE_CANVAS)
// "nav shot": what is on the panel right now (overlay if shown, else canvas) as hex rows over USB.
// Physical framebuffer layout (stride x rows, not rotated); the PC script turns it into a PNG.
static uint16_t *shotCopy = nullptr;
static size_t shotN = 0;
static void shotGrab(void *) {
    auto *cv = static_cast<Arduino_Canvas *>(tft.native());
    uint16_t *fb = cv ? cv->getFramebuffer() : nullptr;
    if (fb && shotCopy) memcpy(shotCopy, fb, shotN * 2);
}
static void ultraShot() {
    const int stride = TFT_HEIGHT, rows = TFT_WIDTH;
    shotN = size_t(stride) * rows;
    shotCopy = (uint16_t *)heap_caps_malloc(shotN * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!shotCopy) { Serial.println("[SHOT] no memory"); return; }
    const bool ov = canvasOverlayShown();
    if (ov) canvasOverlayDraw(shotGrab, nullptr, false); // fn sees the overlay buffer
    else shotGrab(nullptr);
    Serial.printf("[SHOT] begin %d %d rot=%d overlay=%d\n", stride, rows, tft.getRotation(), ov ? 1 : 0);
    constexpr int room = 8 + 410 * 4 + 2;
    char *line = (char *)heap_caps_malloc(room, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); // B6: was 1.6 KB static internal RAM
    if (!line) { free(shotCopy); shotCopy = nullptr; Serial.println("[SHOT] no memory"); return; }
    for (int y = 0; y < rows; y++) {
        int n = snprintf(line, room, "S%03d ", y);
        const uint16_t *p = shotCopy + size_t(y) * stride;
        for (int x = 0; x < stride && n < room - 5; x++) n += snprintf(line + n, 5, "%04X", p[x]);
        Serial.println(line);
    }
    Serial.println("[SHOT] end");
    free(line);
    free(shotCopy);
    shotCopy = nullptr;
}
#endif

uint32_t navCallback(cmd *c) {
    Command cmd(c);
    volatile bool *var = &NextPress;
    Argument arg = cmd.getArgument("command");
    Argument arg2 = cmd.getArgument("duration");
    String _dur = arg2.getValue();
    _dur.trim();
    int dur = 1;

    if (_dur.length() > 0) {
        dur = arg2.getValue().toInt();
        if (dur < 0) dur = 1; // heavy fingers on the remote interface
    }
    String nav = arg.getValue();
    nav.trim();

    // Here send press response only to USB serial to avoid problems with BLE app
#if __has_include(<ultra_ui.h>)
    extern bool ultraBack();
    if(nav=="esc" && ultraBack()) return true;
    if(ultraOverlayBusy() && (nav=="nextpage" || nav=="prevpage")){
        extern int ultraLayer();
        extern bool ultraMenuGesture(uint32_t,int,int,int,int);
        return ultraMenuGesture(ultraToolInstance(),ultraLayer(),0,0,nav=="nextpage"?1:-1);
    }
    if(nav=="home"){
        ultraRequestHome();   // never a stop (Build 13)
        return true;
    }
    if(nav=="toggle"){        // same as POWER (upper) short: face <-> tool
        ultraToggleHome();
        return true;
    }
    if(nav=="stop"){           // same as BOOT held 2 s
        if(!ultraRequestStop(ultraToolInstance())) Serial.println("[Session] nothing to stop");
        return true;
    }
    if(nav=="open"){           // same as a tap on the session pill
        ultraOverlayOpen();
        return true;
    }
    if(nav=="hangtest"){       // test only: running Timer ignores Esc until restart
        ultraHangTest=true;
        Serial.println("[Session] hangtest on");
        return true;
    }
    if(nav=="pull"){           // test: same as pulling the quick menu down on the face
        extern volatile bool ultraOnFace, ultraPullDown;
        if(ultraOnFace) ultraPullDown=true; else Serial.println("[Nav] not on face");
        return true;
    }
    if(nav.startsWith("csi:")){ extern void ultraCsiUsb(const String &); ultraCsiUsb(nav.substring(4)); return true; }   // 30.12.2026 Bewegung: Messprobe
    if(nav.startsWith("mesh:")){ extern void ultraMeshUsb(const String &); ultraMeshUsb(nav.substring(5)); return true; }
    if(nav=="mem" || nav.startsWith("mem:")){ extern void ultraMemReport(const String &); ultraMemReport(nav.substring(4)); return true; }
    if(nav=="dim"){            // test: as if nobody had touched the watch for the dim time
        extern bool ultraInApp();
        previousMillis=millis()-(ultraInApp()?60000UL:bruceConfig.dimmerSet*1000UL)-50;
        return true;
    }
    if(nav.startsWith("schlaf")){ extern void ultraSleepUsb(const String &); ultraSleepUsb(nav.substring(6)); return true; }
    if(nav=="locks"){ extern void inputLockReport(); inputLockReport(); return true; }
    if(nav=="boot"){ extern void ultraBootReason(bool); ultraBootReason(false); return true; }
    if(nav=="usbinfo"){        // test: last USB drive result (NVS ultra-ui/usbLast)
        extern void ultraUsbInfo();
        ultraUsbInfo();
        return true;
    }
    if(nav.startsWith("subdry:") || nav.startsWith("subtx:")){ // test liri18: RAW .sub timing (dry = nothing radiated)
        extern void ultraSubTxUsb(const String &,bool);
        const bool dry=nav.startsWith("subdry:");
        ultraSubTxUsb(nav.substring(dry?7:6),dry);
        return true;
    }
    if(nav.startsWith("subtext:")){ // test E5: .sub -> .txt + .html without the screen
        extern void ultraSubTextUsb(const String &);
        ultraSubTextUsb(nav.substring(8));
        return true;
    }
    if(nav.startsWith("finder:")){ // 29.12.2026 Frequenzfinder: "<kHz>" = hit there, "<kHz>,<file.raws>" = process a recording
        extern void ultraFinderUsb(const String &);
        ultraFinderUsb(nav.substring(7));
        return true;
    }
    if(nav.startsWith("remote:")){ // 31.12.2026 FB1 Fernbedienungen: list|cats|cat:<label>|open:<id>|mk:..|rm:..|send:..|home
        extern void ultraRemoteUsb(const String &);
        ultraRemoteUsb(nav.substring(7));
        return true;
    }
    if(nav.startsWith("peil:")){ // 30.12.2026 Peilmodus on "<kHz>", from the Frequenzfinder screen
        extern void ultraPeilUsb(const String &);
        ultraPeilUsb(nav.substring(5));
        return true;
    }
    if(nav.startsWith("rec:")){ // E1: Signalmesser OOK recording start | stop | last
        extern void ultraRecUsb(const String &);
        ultraRecUsb(nav.substring(4));
        return true;
    }
    if(nav.startsWith("probe:")){ // 24.12.2026 Etappe 0: Sub-GHz-Messprobe
        extern void ultraProbeUsb(const String &);
        ultraProbeUsb(nav.substring(6));
        return true;
    }
    if(nav=="subscreen"){      // test S9: next .sub send screen runs dry (nothing radiated), Stop testable
        extern void ultraSubDryScreen();
        ultraSubDryScreen();
        return true;
    }
    if(nav.startsWith("sleeptest:")){ // deep sleep with timer wake-up (seconds), checks display off + restart
        const int s=constrain(int(nav.substring(10).toInt()),3,60);
        Serial.printf("[Sleep] %d s\n",s);Serial.flush();delay(100);
        esp_sleep_enable_timer_wakeup(uint64_t(s)*1000000);
        extern void goToDeepSleep();
        goToDeepSleep();
        return true;
    }
    if(nav.startsWith("subgen:")){ // "subgen:<values>,<path>": own RAW test file with a known pattern
        const int c=nav.indexOf(',');
        const uint32_t n=nav.substring(7,c).toInt();
        const String path=nav.substring(c+1);
        if(c<0 || SD.exists(path)){Serial.println("[SUBGEN] vorhanden/Fehler");return true;}
        File f=SD.open(path,FILE_WRITE);
        if(!f){Serial.println("[SUBGEN] SD");return true;}
        f.print("Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n");
        uint64_t sum=0;String line;line.reserve(4600);
        for(uint32_t i=0;i<n;++i){
            const uint32_t d=200+(i*37)%800;
            if(i%512==0)line=i?"\nRAW_Data:":"RAW_Data:";
            line+=(i&1)?" -":" ";line+=String((unsigned long)d);sum+=d;
            if(i%512==511 || i+1==n)f.print(line);
        }
        f.print("\n");f.close();
        Serial.printf("[SUBGEN] n=%lu us=%llu\n",(unsigned long)n,sum);
        return true;
    }
    if(nav.startsWith("fdump:")){ // test liri23: any SD file as hex lines (no modal "too big")
        const String path=nav.substring(6);
        File f=SD.open(path,FILE_READ);
        if(!f || f.isDirectory()){if(f)f.close();Serial.println("[FDUMP] fehlt");return true;}
        Serial.printf("[FDUMP] size=%u %s\n",unsigned(f.size()),path.c_str());
        uint8_t b[48];char line[2*sizeof(b)+16];size_t off=0;
        for(;;){
            const int k=f.read(b,sizeof(b));
            if(k<=0)break;
            int n=snprintf(line,sizeof(line),"%06X ",unsigned(off));
            for(int i=0;i<k;i++)n+=snprintf(line+n,sizeof(line)-n,"%02X",b[i]);
            Serial.println(line);off+=k;
        }
        f.close();
        Serial.println("[FDUMP] end");
        return true;
    }
#if defined(USE_CANVAS)
    if(nav=="fillhold:0" || nav=="fillhold:1"){ canvasFillHold(nav.endsWith("1")); return true; } // test: flicker with/without G1
    if(nav=="pushlog"){ // test: last 128 panel updates: ms, first row, rows, background samples of 64, ms since the fill
        canvasPushLog([](uint32_t ms,int y,int h,int blank,int held){ Serial.printf("[Push] %lu %d %d %d %d\n",(unsigned long)ms,y,h,blank,held); });
        Serial.printf("[Push] end %lu\n",millis());
        return true;
    }
    if(nav=="shot"){ ultraShot(); return true; } // screenshot for the design map (reads only)
#endif
    if(nav.startsWith("tilt:")){ // test: pretend a position for films, "nav tilt:0,4096,0"; "nav tilt:0" = sensor again
        extern volatile int32_t ultraTiltFake[3];
        int v[3]={0,0,0};
        sscanf(nav.c_str()+5,"%d,%d,%d",&v[0],&v[1],&v[2]);
        for(int i=0;i<3;i++) ultraTiltFake[i]=v[i];
        return true;
    }
    if(nav.startsWith("vlook:")){ // test: copy what the player sends straight to the panel into the canvas (for «nav shot»)
        extern volatile bool ultraVideoLook;
        ultraVideoLook=nav.endsWith("1");
        return true;
    }
    if(nav.startsWith("escin:")){ // test: "nav escin:15000,3" = Esc after 15 s, 3x every 2 s (USB tools have no COM port)
        static esp_timer_handle_t timer=nullptr; static volatile int left=0;
        int ms=0,n=1; sscanf(nav.c_str()+6,"%d,%d",&ms,&n);
        if(!timer){
            esp_timer_create_args_t a={}; a.name="escin";
            a.callback=[](void*){ EscPress=true; AnyKeyPress=true; if(--left>0) esp_timer_start_once(timer,2000000); };
            esp_timer_create(&a,&timer);
        }
        esp_timer_stop(timer); left=max(1,n); esp_timer_start_once(timer,uint64_t(max(100,ms))*1000);
        return true;
    }
    if(nav=="session"){
        ultraSessionInfo();
        return true;
    }
    if(nav.startsWith("pic:")){ // test: start picture / dial background from SD (stored, active after restart)
        extern void ultraPicUsb(const String &);
        ultraPicUsb(nav.substring(4));
        return true;
    }
    if(nav.startsWith("design")){ // E4 test: "nav design?" / "nav design!<hex>" (record, ab Neustart)
        extern void ultraDesignUsb(const String &);
        ultraDesignUsb(nav.substring(6));
        return true;
    }
    if(nav.startsWith("std:")){ // test: standard pictures (P3), plan/load, optional =<sd folder> offline
        extern void ultraStdUsb(const String &);
        ultraStdUsb(nav.substring(4));
        return true;
    }
    // 13f USB guard test: "nav txtest" (starts in 3 s, close COM6 meanwhile),
    // "nav txresult", "nav txguard" (on) / "nav txstock" (stock 100 ms wait).
    if(nav=="txtest"){ ultraSerialTest(dur>1?dur:3); return true; }
    if(nav=="txresult"){ ultraSerialReport(); return true; }
    if(nav=="txguard"){ ultraSerialGuard(true); return true; }
    if(nav=="txstock"){ ultraSerialGuard(false); return true; }
    if(nav.startsWith("grab:")){ // test: "nav grab:x1,y1,x2,y2[,x3,y3[,x4,y4]] ms" holds, then ms per leg
        extern volatile int ultraFakeDrag[8], ultraFakePath;
        extern volatile uint32_t ultraFakeDragFrom, ultraFakeDragMs;
        int v[8]={0};
        const int n=sscanf(nav.c_str()+5,"%d,%d,%d,%d,%d,%d,%d,%d",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&v[7]);
        if(n<4 || n%2){ Serial.println("[Touch] use nav grab:x1,y1,x2,y2[,...] ms"); return true; }
        for(int i=0;i<8;i++) ultraFakeDrag[i]=v[i];
        ultraFakeDragMs=max(100,min(10000,dur));
        ultraFakeDragFrom=millis();
        ultraFakePath=n/2;
        return true;
    }
    if(nav.startsWith("drag:")){ // test: "nav drag:x1,y1,x2,y2[,x3,y3,x4,y4] ms"
        extern volatile int ultraFakeDrag[8];
        extern volatile uint32_t ultraFakeDragFrom, ultraFakeDragMs;
        extern volatile uint8_t ultraFakeDragN;
        int v[8]={0}, n=0;
        String rest=nav.substring(5);
        while(n<8 && rest.length()){
            const int c=rest.indexOf(',');
            v[n++]=(c<0?rest:rest.substring(0,c)).toInt();
            rest=c<0?String():rest.substring(c+1);
        }
        if(n!=4 && n!=8){ Serial.println("[Touch] use nav drag:x1,y1,x2,y2[,x3,y3,x4,y4] ms"); return true; }
        for(int i=0;i<8;i++) ultraFakeDrag[i]=v[i];
        ultraFakeDragMs=max(60,min(10000,dur));
        ultraFakeDragFrom=millis();
        ultraFakeDragN=n/4;
        Serial.printf("[Touch] drag %d finger %u ms\n",n/4,(unsigned)ultraFakeDragMs);
        return true;
    }
    if(nav.startsWith("touch:")){ // test: "nav touch:x,y ms" = finger at x,y for ms
        extern volatile int ultraFakeTouchX, ultraFakeTouchY;
        extern volatile uint32_t ultraFakeTouchUntil;
        const int comma=nav.indexOf(',');
        if(comma<0){ Serial.println("[Touch] use nav touch:x,y ms"); return true; }
        ultraFakeTouchX=nav.substring(6,comma).toInt();
        ultraFakeTouchY=nav.substring(comma+1).toInt();
        ultraFakeTouchUntil=(millis()+(uint32_t)max(30,min(10000,dur)))|1u;
        Serial.printf("[Touch] %d,%d for %d ms\n",(int)ultraFakeTouchX,(int)ultraFakeTouchY,max(30,min(10000,dur)));
        return true;
    }
#endif
#if __has_include(<ultra_ui.h>)
    if(ultraOverlayBusy()) return true; // never pass through to a covered app
#endif
    if (nav == "next") {
        Serial.println("Next Pressed");
        var = &NextPress;
    } else if (nav == "prev") {
        Serial.println("Prev Pressed");
        var = &PrevPress;
    } else if (nav == "esc") {
        Serial.println("Esc Pressed");
        var = &EscPress;
    } else if (nav == "up") {
        Serial.println("Up Pressed");
        var = &UpPress;
    } else if (nav == "down") {
        Serial.println("Down Pressed");
        var = &DownPress;
    } else if (nav == "select" || nav == "sel") {
        Serial.println("Select Pressed");
        var = &SelPress;
    } else if (nav == "nextpage") {
        Serial.println("Next Page Pressed");
        var = &NextPagePress;
    } else if (nav == "prevpage") {
        Serial.println("Prev Page Pressed");
        var = &PrevPagePress;
    } else {
        serialDevice->println(
            "Unknown command, use: \n\"nav Next\" or \n\"nav Prev\" or \n\"nav Esc\" or \n\"nav Select\" or "
            "\n\"nav Up\" or \n\"nav Down\" or \n\"nav NextPage\" or \n\"nav PrevPage\""
        );
        return false;
    }
    // wakeUpScreen(); // Do not wakeup screen if it is dimmed and using Remote control
    unsigned long tmp = millis();
    while (millis() <= tmp + dur) {
        if (*var == false) {
            AnyKeyPress = true;
            SerialCmdPress = true;
            *var = true;
            if (!LongPress) break;
        }
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
    tmp = millis() - tmp;
    Serial.printf("and Released after %lums", tmp);
    optionsList();

    return true;
}

uint32_t optionsCallback(cmd *c) {
    Command cmd(c);
    Argument arg = cmd.getArgument("run");
    // int opt = arg.getValue().startsWith("-") ? -1 : arg.getValue().toInt();
    int opt = arg.getValue().toInt();

#if __has_include(<ultra_ui.h>)
    String label;
    if(ultraChoose(opt,label))serialDevice->printf("Selected option %d: %s\n",opt,label.c_str());
    else optionsList();
#else
    if (opt >= 0 && opt < options.size()) {
        // wakeUpScreen(); // Do not wakeup screen if it is dimmed and using Remote control
        forceMenuOption = opt;
        serialDevice->printf(
            "Selected option %d: %s\n", forceMenuOption, options[forceMenuOption].label.c_str()
        );
        vTaskDelay(30 / portTICK_PERIOD_MS);
        optionsList();
    } else if (options.size() > 0) {
        optionsList();
    } else serialDevice->println("No options Available");
#endif
    return true;
}
uint32_t optionsJsonCallback(cmd *c) {
    String response = getOptionsJSON(); // core/utils.h
    serialDevice->println(response);
    return true;
}

uint32_t displayCallback(cmd *c) {
    Command cmd(c);
    Argument arg = cmd.getArgument("option");
    String opt = arg.getValue();
    if (opt == "start") {
        serialDevice->println("Display: Started async serial");
        tft.startAsyncSerial();
        tft.getTftInfo();
    } else if (opt == "stop") {
        serialDevice->println("Display: Stopped async serial");
        tft.stopAsyncSerial();
    } else if (opt == "status") {
        if (tft.getLogging()) serialDevice->println("Display: Logging tft is ACTIVATED");
        else serialDevice->println("Display: Logging tft is DEACTIVATED");
    } else if (opt == "dump") {
        // eigen: was 32 KB on the 8 KB serial task stack; a static buffer would cost 32 KB internal RAM
        // forever (BLE/WiFi need it) -> allocate in PSRAM only while dumping
        const size_t binCap = MAX_LOG_ENTRIES * MAX_LOG_SIZE;
        uint8_t *binData = (uint8_t *)heap_caps_malloc(binCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!binData) binData = (uint8_t *)malloc(binCap);
        if (!binData) {
            serialDevice->println("Display: not enough memory for dump");
            return false;
        }
        size_t binSize = 0;
        tft.getBinLog(binData, binSize);

        serialDevice->println("Binary Dump:");
        for (size_t i = 0; i < binSize; i++) {
            if (i % 16 == 0) serialDevice->println();
            // if (i % 16 == 0) serialDevice->printf("\n%04X: ", i);
            serialDevice->printf("%02X ", binData[i]);
        }
        free(binData);
        serialDevice->println("\n[End of Dump]");
    } else if (opt == "info") {
        serialDevice->println(
            TFT_WIDTH + String("x") + TFT_HEIGHT + String("x") + bruceConfigPins.rotation
        );
    } else {
        serialDevice->println(
            "Display command accept:\n"
            "display start : Start Logging\n"
            "display stop  : Stop Logging\n"
            "display status: Get Logging state\n"
            "display dump  : Dumps binary log"
            "display info  : Get display info"
        );
        return false;
    }
    return true;
}

uint32_t loaderCallback(cmd *c) {
    Command cmd(c);
    String arg = cmd.getArgument("cmd").getValue();
    String appname = cmd.getArgument("appname").getValue();

    std::vector<MenuItemInterface *> _menuItems = mainMenu.getItems();
    int _totalItems = _menuItems.size();

    if (arg == "list") {
        for (int i = 0; i < _totalItems; i++) { serialDevice->println(_menuItems[i]->getName()); }
        serialDevice->println("BadUSB");
        serialDevice->println("WebUI");
        serialDevice->println("LittleFS");
        return true;

    } else if (arg == "open") {
        if (!appname.isEmpty()) {
            // look for a matching name
            for (int i = 0; i < _totalItems; i++) {
                if (appname.equalsIgnoreCase(_menuItems[i]->getName())) {
                    // open the associated app
                    _menuItems[i]->optionsMenu();
                    return true;
                }
            }
// additional shortcuts
#if !defined(LITE_VERSION)
            if (appname.equalsIgnoreCase("badusb")) {
                ducky_setup(hid_usb, false);
                return true;
            } else
#endif
                if (appname.equalsIgnoreCase("webui")) {
                loopOptionsWebUi();
                return true;
            } else if (appname.equalsIgnoreCase("littlefs")) {
                loopSD(LittleFS);
                return true;
            }
            // else no matching app name found
            serialDevice->println("app not found: " + appname);
            return false;
        }

    } else {
        serialDevice->println(
            "Loader command accept:\n"
            "loader list : Lists available applications\n"
            "loader open appname  : Runs the entered application.\n"
        );
        return false;
    }

    // TODO: close: Closes the running application.
    // TODO: info: Displays the loader’s state.
    return false;
}

void createUtilCommands(SimpleCLI *cli) {
    cli->addCommand("battery,bat", batteryCallback);
    cli->addCommand("uptime", uptimeCallback);
    cli->addCommand("date", dateCallback);
    cli->addCommand("i2c", i2cCallback);
    cli->addCommand("free", freeCallback);
    cli->addCommand("info,!,device_info", infoCallback);
    cli->addCommand("help,?,halp", helpCallback);
    cli->addCommand("optionsJSON", optionsJsonCallback);
    Command display = cli->addCommand("display", displayCallback);
    display.addPosArg("option", "dump");

    Command navigation = cli->addCommand("nav,navigate,navigation", navCallback);
    navigation.addPosArg("command");
    navigation.addPosArg("duration", "1");

    Command opt = cli->addCommand("options,option", optionsCallback);
    opt.addPosArg("run", "-1");

    Command loader = cli->addCommand("loader", loaderCallback);
    loader.addPosArg("cmd");
    loader.addPosArg("appname", "none"); // optional
}
