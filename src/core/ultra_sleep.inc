// L1: light sleep probe. Only on request over USB, never by itself. Nothing is transmitted.
// Failure: every sleep has a timer, so the watch always comes back; Wi-Fi/Bluetooth/tool on = refused.
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_wifi.h>
#include <esp_bt.h>
#include <soc/gpio_struct.h>
#include <HWCDC.h>
#include <hal/usb_serial_jtag_ll.h>
#include <soc/rtc_cntl_reg.h>
#include <esp_private/periph_ctrl.h>
int ultraCable();   // interface.cpp
namespace UltraMC { bool probeArm(uint32_t ms); void probeEnd(bool armed); bool running(); bool nightLock(); void nightUnlock(); }
namespace Sleep {
struct Pin { gpio_num_t n; bool high; };
static constexpr Pin pins[]={{GPIO_NUM_14,true},{GPIO_NUM_0,false},{GPIO_NUM_12,false},{GPIO_NUM_7,false}};   // LoRa DIO1, BOOT, touch, POWER (PMU)
static constexpr int kPins=4;
struct Rec { uint32_t ms; uint8_t cause, before, after, armed; };
static Rec rec[40];
static volatile int count=0, total=0, art=0; static volatile bool busy=false; static uint32_t want=0;
static volatile bool slept=false;   // since the last USB plug in
static uint8_t levels(){ uint8_t v=0; for(int i=0;i<kPins;i++) v|=gpio_get_level(pins[i].n)<<i; return v; }
// Callers hold the display, input (I2C) and radio (SPI) locks: no transfer may be cut in half.
static Rec once(uint32_t ms){
    Rec r{};
    uint32_t type[kPins], ena[kPins];
    r.before=levels();
    for(int i=0;i<kPins;i++){
        type[i]=GPIO.pin[pins[i].n].int_type; ena[i]=GPIO.pin[pins[i].n].int_ena;
        gpio_intr_disable(pins[i].n);
        if(bool(r.before>>i&1)==pins[i].high) continue;          // already at its wake level: would never sleep
        gpio_wakeup_enable(pins[i].n,pins[i].high?GPIO_INTR_HIGH_LEVEL:GPIO_INTR_LOW_LEVEL);
        r.armed|=1<<i;
    }
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup(uint64_t(ms)*1000);
    const int64_t t=esp_timer_get_time();
    const esp_err_t e=esp_light_sleep_start();
    slept=true;
    r.after=levels();
    r.ms=uint32_t((esp_timer_get_time()-t)/1000);
    r.cause=e?255:uint8_t(esp_sleep_get_wakeup_cause());
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    for(int i=0;i<kPins;i++){                                     // interrupts exactly as before
        gpio_wakeup_disable(pins[i].n);
        gpio_set_intr_type(pins[i].n,gpio_int_type_t(type[i]));
        GPIO.status_w1tc=1UL<<pins[i].n;
        GPIO.pin[pins[i].n].int_ena=ena[i];
    }
    return r;
}
static void job(void*){
    vTaskDelay(pdMS_TO_TICKS(400));                               // the answer reaches the PC first
    for(int i=0;i<total;i++){
        inputLock();                                              // always input, display, radio
        bool ok;
        {
            GuitionCanvasGuard frame;
            ok=UltraMC::probeArm(art==1?want/2:0);
            if(ok){rec[i]=once(want);UltraMC::probeEnd(art==1);}
        }
        inputUnlock();
        if(!ok) break;
        count=i+1;
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    busy=false;
    vTaskDelete(nullptr);
}
// ---- L2: the real sleep, called by the loops behind the dimmed or dark screen ----
// Failure: at most 10 s per sleep, so alarm, clock and radio always get their turn; anything unclear = stay awake.
static uint32_t awakeUntil=0, forceUntil=0;                       // force: test with the cable in the PC, 60 s
static uint32_t nSleep=0, nWake[kPins]={}, nTimer=0, nErr=0; static uint64_t sleptMs=0; static uint32_t since=0;
static const char *why="";
static void stay(uint32_t ms){const uint32_t t=millis()+ms; if(int32_t(t-awakeUntil)>0) awakeUntil=t;}
static bool forced(){return forceUntil && int32_t(forceUntil-millis())>0;}
static bool idlePins(){const uint8_t v=levels(); for(int i=0;i<kPins;i++) if(bool(v>>i&1)==pins[i].high) return false; return true;}
// US2: light sleep stops the USB block. Awake again it has lost its address, but the PC noticed no unplug (measured:
// Windows still lists COM6, nothing answers, for minutes). So: no sleep with a cable, and after any sleep the first
// cable gets one unplug and plug in by software. Failure: charger without a PC = 3 tries, then quiet.
static bool usbHard=false; static uint32_t nHard=0; static uint8_t usbSaw=0;
static volatile bool cable=false; static uint32_t cableRead=0, usbQuiet=0, usbOff=0; static int usbTries=0; static uint32_t nPlug=0;
static void readCable(){
    const uint32_t t=millis();
    if(cableRead && t-cableRead<1000) return;
    cableRead=t|1u;
    const int v=ultraCable();
    if(v<0 || bool(v)==cable) return;                             // no answer: keep the last state
    cable=v; usbTries=0; usbQuiet=t;
}
static bool otgOwnsUsb(){return (READ_PERI_REG(RTC_CNTL_USB_CONF_REG)&(RTC_CNTL_SW_HW_USB_PHY_SEL|RTC_CNTL_SW_USB_PHY_SEL))==(RTC_CNTL_SW_HW_USB_PHY_SEL|RTC_CNTL_SW_USB_PHY_SEL);}
static void usbDetach(bool hard){                                  // hard: hold both lines low
    if(hard){
        USB_SERIAL_JTAG.conf0.usb_pad_enable=0;
        for(gpio_num_t n:{GPIO_NUM_19,GPIO_NUM_20}){gpio_config_t c{}; c.pin_bit_mask=1ULL<<n; c.mode=GPIO_MODE_OUTPUT_OD; gpio_config(&c); gpio_set_level(n,0);}
        return;
    }
    PERIPH_RCC_ATOMIC(){usb_serial_jtag_ll_enable_bus_clock(true);usb_serial_jtag_ll_reset_register();}
    USB_SERIAL_JTAG.conf0.phy_sel=0;
    USB_SERIAL_JTAG.conf0.pad_pull_override=1;
    USB_SERIAL_JTAG.conf0.dp_pullup=0;
    USB_SERIAL_JTAG.conf0.dp_pulldown=1;
    USB_SERIAL_JTAG.conf0.dm_pulldown=1;
}
static void usbAttach(){
    if(usbHard) for(gpio_num_t n:{GPIO_NUM_19,GPIO_NUM_20}) {gpio_config_t c{}; c.pin_bit_mask=1ULL<<n; c.mode=GPIO_MODE_DISABLE; gpio_config(&c);}
    usbHard=false;
    USB_SERIAL_JTAG.conf0.dp_pulldown=0;
    USB_SERIAL_JTAG.conf0.dm_pulldown=0;
    USB_SERIAL_JTAG.conf0.dp_pullup=1;
    USB_SERIAL_JTAG.conf0.pad_pull_override=0;
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY|USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT|USB_SERIAL_JTAG_INTR_BUS_RESET);
    USB_SERIAL_JTAG.conf0.usb_pad_enable=1;
}
static void usbWatch(){                                           // input task, also with a bright screen
    static const uint32_t wait[3]={1500,4000,15000};
    const uint32_t t=millis();
    if(usbOff){
        if(t-usbOff<400) return;                                  // the PC has to see the unplug
        const bool still=HWCDC::isPlugged();                      // its frames still arrive: it saw nothing
        usbSaw=usbHard?(still?4:3):(still?2:1);
        if(still && !usbHard){usbHard=true;++nHard;usbDetach(true);usbOff=t|1u;return;}
        usbOff=0; usbQuiet=t;
        usbAttach();
        return;
    }
    readCable();
    if(!cable || forced() || otgOwnsUsb()){usbQuiet=t;return;}
    if(slept){if(t-usbQuiet<600) return;}
    else {
        if(HWCDC::isPlugged()){usbTries=0;usbQuiet=t;return;}
        if(usbTries>=3 || t-usbQuiet<wait[usbTries]) return;
        ++usbTries;
    }
    slept=false; ++nPlug;
    usbDetach(false);
    usbOff=t|1u;
}
static bool allowed(){
    wifi_mode_t w=WIFI_MODE_NULL;
    if(int32_t(awakeUntil-millis())>0) why="gerade aktiv";
    else if(busy || SerialCmdPress || ultraStopping() || ringing.load()) why="Bedienung";
    else if((cable || usbOff || HWCDC::isPlugged()) && !forced()) why="USB";
    else if(ultraToolInstance()) why="Werkzeug";
    else if(esp_wifi_get_mode(&w)==ESP_OK && w!=WIFI_MODE_NULL) why="WLAN";
    else if(esp_bt_controller_get_status()==ESP_BT_CONTROLLER_STATUS_ENABLED) why="Bluetooth";
    else if(!idlePins()) why="Taste/Funk";
    else return true;
    return false;
}
static void idle(int32_t ms){
    ms=min<int32_t>(ms,10000);
    if(ms<20) return;
    readCable();
    if(!allowed()) return;
    Rec r{}; bool done=false;
    inputLock();
    {
        GuitionCanvasGuard frame;
        if(UltraMC::nightLock()){                                 // false = radio is sending or a message is open
            if((dimmer || isScreenOff) && allowed()){r=once(ms);done=true;}
            UltraMC::nightUnlock();
        } else why="Funk aktiv";
    }
    inputUnlock();
    if(!done) return;
    ++nSleep; sleptMs+=r.ms; why="";
    if(r.cause==ESP_SLEEP_WAKEUP_GPIO){
        for(int i=0;i<kPins;i++) if(bool(r.after>>i&1)==pins[i].high) ++nWake[i];
        stay(bool(r.after&1)?500:1500);                           // packet: decode, answer; finger or key: input task takes over
    } else if(r.cause==ESP_SLEEP_WAKEUP_TIMER) ++nTimer;
    else {++nErr; stay(1000);}
}
static void usb(const String &q){
    if(q==":ein" || q==":aus"){
        forceUntil=q==":ein"?(millis()+60000)|1u:0;
        if(forceUntil){nSleep=nTimer=nErr=0;sleptMs=0;memset(nWake,0,sizeof nWake);since=millis();}
        Serial.printf("[Schlaf] Test mit USB %s\n",forceUntil?"60 s":"aus");
        return;
    }
    if(q=="?"){
        Serial.printf("[Schlaf] echt=%lu schlaf=%llu ms von %lu ms funk=%lu boot=%lu finger=%lu power=%lu zeit=%lu fehler=%lu wach='%s'\n",
            (unsigned long)nSleep,(unsigned long long)sleptMs,(unsigned long)(millis()-since),(unsigned long)nWake[0],(unsigned long)nWake[1],
            (unsigned long)nWake[2],(unsigned long)nWake[3],(unsigned long)nTimer,(unsigned long)nErr,why);
        Serial.printf("[USB] kabel=%d pc=%d neu angemeldet=%lu versuche=%d hart=%lu bemerkt=%d\n",(int)cable,(int)HWCDC::isPlugged(),(unsigned long)nPlug,usbTries,(unsigned long)nHard,(int)usbSaw);
        Serial.printf("[Schlaf] fertig=%d %d/%d art=%d ms=%lu\n",!busy,(int)count,(int)total,(int)art,(unsigned long)want);
        for(int i=0;i<count;i++) Serial.printf("[Schlaf] %d ms=%lu grund=%d vorher=%d nachher=%d bereit=%d\n",i+1,(unsigned long)rec[i].ms,rec[i].cause,rec[i].before,rec[i].after,rec[i].armed);
        return;
    }
    wifi_mode_t w=WIFI_MODE_NULL; esp_wifi_get_mode(&w);
    int n=0,ms=0,a=0;
    if(sscanf(q.c_str(),":%d,%d,%d",&n,&ms,&a)!=3 || n<1 || n>40 || ms<200 || ms>20000 || a<0 || a>1){Serial.println("[Schlaf] nav schlaf:<1-40>,<200-20000 ms>,<0|1>");return;}
    if(busy || w!=WIFI_MODE_NULL || esp_bt_controller_get_status()==ESP_BT_CONTROLLER_STATUS_ENABLED || ultraToolInstance() || (a && !UltraMC::running())){Serial.println("[Schlaf] abgelehnt");return;}
    total=n; want=ms; art=a; count=0; busy=true;
    if(xTaskCreatePinnedToCore(job,"SleepProbe",4096,nullptr,1,nullptr,1)!=pdPASS) busy=false;
    Serial.printf("[Schlaf] start=%d\n",(int)busy);
}
} // namespace Sleep
void ultraSleepUsb(const String &q){Sleep::usb(q);}
void ultraUsbWatch(){Sleep::usbWatch();}
