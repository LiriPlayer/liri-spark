#include "ultra_tx.h"
#include "esp_task_wdt.h"
namespace UltraSend {
using UltraPacket::bytes;
constexpr uint32_t holdMs=1500, timeoutMs=60000;
// SF9, BW125, explicit header, CRC, CR4/7, preamble 8, no LDRO.
constexpr unsigned blocks=(8*bytes+16-4*9+8+20+35)/36;
constexpr uint32_t airUs=4096*((8+8+blocks*7)*4+17)/4;
static_assert(airUs==254976,"Review profile and timing before changing packet size");
constexpr uint8_t example[bytes]={'T','W','1','4',1,1,14,'T','-','W','A','T','C','H','-','T','E','S','T',0,1,0xce,0xaf};

// Updated from the board input task and read by the foreground task under inputLock.
// liri23: the CST9217 drops single samples while a finger rests and the input task can pause
// while the screen flushes. A gap up to graceMs keeps the hold; small finger movement is fine
// (only leaving the button area cancels). Previously one missing sample restarted at 0 %.
struct Hold {
    static constexpr uint32_t graceMs=250;
    bool active=false,ready=false,tracking=false;
    uint32_t start=0,last=0;
    void sample(bool down,int x,int y,bool awake,uint32_t now){
        if(!active) return;
        if(!down){
            ready=true;
            if(tracking && now-last>graceMs) tracking=false;
            return;
        }
        if(!ready) return;
        // 12 px slack around the drawn button so a rolling fingertip stays inside.
        if(!awake || x<22 || x>=tftWidth-22 || y<tftHeight-97 || y>=tftHeight-5){
            tracking=false;ready=false;return;
        }
        if(!tracking || now-last>graceMs){tracking=true;start=now;}
        last=now;
    }
    uint32_t elapsed(uint32_t now) const {
        return tracking && now-last<=graceMs ? last-start : 0;
    }
};
static Hold hold;
static void paint(unsigned number,unsigned percent){
    using namespace UltraMeter;
    GuitionCanvasGuard frame;
    const int w=tftWidth,h=tftHeight,cx=w/2;
    char title[32];
    snprintf(title,sizeof(title),"Testpaket #%u",number);
    tft.fillScreen(0);
    ultraText(title,cx,39,w-90,radioAccent(),0);
    const int top=(h-374)/2+69;
    tft.fillRoundRect(34,top,w-68,154,20,SparkUI::menu().surface);
    ultraText("Profil 1   868,3 MHz",cx,top+29,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText("LoRa   SF9   125 kHz",cx,top+61,w-90,SparkUI::menu().secondary,SparkUI::menu().surface);
    ultraText("23 Bytes   255 ms",cx,top+93,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText("Intern   -9 dBm",cx,top+126,w-90,orange,SparkUI::menu().surface);
    ultraText("Einmal senden",cx,h-122,w-90,SparkUI::menu().secondary,0);
    tft.fillRoundRect(34,h-85,w-68,68,24,SparkUI::menu().active);
    tft.drawRoundRect(34,h-85,w-68,68,24,radioAccent());
    ultraText("1,5 s halten",cx,h-51,w-100,radioAccent(),SparkUI::menu().active);
    if(percent) tft.fillRoundRect(52,h-32,max(6,int((w-104)*percent/100)),6,3,radioAccent());
}
static bool stopped(){return returnToMenu || ultraStopping() || ultraOverlayBusy();}
// liri18: shared 1.5 s hold for the test packet and RAW .sub files; draw(percent) paints.
template<class Draw> static bool confirmWith(const char *status,Draw draw){
    const uint32_t started=millis();
    ultraToolStatus(status);
    draw(0u);
    inputLock();
    hold=Hold{};hold.active=true;
    inputUnlock();
    unsigned shown=0;
    bool accepted=false;
    while(!stopped() && millis()-started<timeoutMs){
        inputLock();
        const bool cancel=EscPress || SelPress || NextPagePress || PrevPagePress;
        EscPress=false;SelPress=false;NextPagePress=false;PrevPagePress=false;
        touchPoint.Clear();AnyKeyPress=false;SerialCmdPress=false;
        const auto ms=hold.elapsed(millis());
        inputUnlock();
        if(cancel) break;
        if(ms>=holdMs){accepted=true;break;}
        unsigned progress=ms*20/holdMs;
        if(shown!=progress){draw(progress*5);shown=progress;}
        delay(20);
    }
    inputLock();
    hold=Hold{};
    inputUnlock();
    return accepted && !stopped();
}
static bool confirm(unsigned number){
    return confirmWith("Senden 868,3",[&](unsigned p){paint(number,p);});
}

static const char *check(Module &mod,SX1262 &radio,uint8_t *data){
    if(UltraPacket::validate(data,bytes)) return "Paket ungueltig";
    if(radio.getTimeOnAir(bytes)!=airUs) return "Sendezeit falsch";
    const uint8_t wr[]={RADIOLIB_SX126X_CMD_WRITE_BUFFER,0};
    const uint8_t rd[]={RADIOLIB_SX126X_CMD_READ_BUFFER,0};
    UltraMeter::PacketBuffer rx;
    uint8_t *readback=rx.data;
    if(!readback)return "RAM fehlt";
    if(mod.SPIwriteStream(wr,2,data,bytes)!=RADIOLIB_ERR_NONE ||
       mod.SPIreadStream(rd,2,readback,bytes)!=RADIOLIB_ERR_NONE) return "Pufferfehler";
    if(memcmp(data,readback,bytes) || UltraPacket::validate(readback,bytes)) return "Vergleich falsch";
    Serial.printf("[SubGHz] SX1262 buffer OK, %u bytes, %lu us\n",
                  unsigned(bytes),(unsigned long)airUs);
    return UltraTx::attempt(radio,readback,bytes,airUs,stopped);
}
static void openTest(const uint8_t *data,size_t n){
    if(!data && !n){data=example;n=bytes;}
    if(UltraPacket::validate(data,n)){displayError("Paket ungueltig",true);return;}
    UltraMeter::PacketBuffer tx;
    uint8_t *packet=tx.data;
    if(!packet){displayError("RAM fehlt",true);return;}
    memcpy(packet,data,bytes);
    bool checked=false;
    bool ok=UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char *{
        // Initialise the driver before the common standby/sleep path, including aborts.
        const auto cfg=UltraPacket::profile();
        if(cfg.frequency!=UltraTx::centerMHz || cfg.power!=UltraTx::powerDbm) return "Profilfehler";
        if(radio.begin(cfg)!=RADIOLIB_ERR_NONE) return "SX1262 fehlt";
        if(!confirm(unsigned(packet[19])*256+packet[20])) return nullptr;
        const char *err=check(mod,radio,packet);
        checked=!err;
        return err;
    },"Testpaket");
    if(ok && checked && !stopped()){
        ultraToolStatus("Gesendet");
        displaySuccess("Gesendet, Empfang offen",false);
        for(int i=0;i<75 && !stopped();++i) delay(20);
    }
}
} // namespace UltraSend

// liri18 · RAW .sub (OOK) on the SX1262: carrier on = SetTxContinuousWave, off = SetFs
// (synthesizer stays locked, PA off). Absolute schedule, no drawing/SD/serial inside the loop.
// dry=true runs the identical loop with SetFs for "on" (nothing radiated) to measure timing.
#include "ultra_sub_raw.h"
#include "ultra_sub_key.h"    // 28.12.2026: Key-/Protokoll-.sub ueber Bruces Encoder
namespace UltraSubTx {
constexpr int8_t powerDbm=10;          // 10 mW at the chip; limits: 10 mW ERP (433), 25 mW ERP (868)
constexpr uint8_t rampCode=0x01;       // SX126x SetTxParams ramp 20 µs (RadioLib default 200 µs)
// E1: the carrier appears ~20 µs after SetTxContinuousWave but ends at once (measured with a Flipper as
// receiver, all lengths alike, MESSWERTE.md §4). Switching off later gives the pulse its full length.
constexpr uint32_t offLagUs=20;
constexpr uint8_t cmdFs=0xC1,cmdCw=0xD1,cmdTxParams=0x8E,cmdStatus=0xC0;
struct Stats {
    uint32_t lateMax=0,lateMaxAt=0,busyMax=0,cmds=0,late50=0,ms=0,readyUs=0;
    uint64_t lateSum=0;
    bool aborted=false,busyTimeout=false;
    uint8_t txStatus=0;
};
static int stopTop=0;                          // S19: top of the «Stopp» area of the D+ window
static volatile int64_t liveT0=0;              // start of the running send (esp_timer), 0 = none
static bool waitBusy(int busy){
    int spin=0;
    while(gpio_get_level(gpio_num_t(busy))){ if(++spin>200000) return false; }
    return true;
}
static bool command(SPIClass *bus,int cs,int busy,const uint8_t *d,size_t n){
    if(!waitBusy(busy)) return false;
    static const SPISettings fast(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0);
    bus->beginTransaction(fast);
    gpio_set_level(gpio_num_t(cs),0);
    bus->writeBytes(d,n);
    gpio_set_level(gpio_num_t(cs),1);
    bus->endTransaction();
    return true;
}
static uint8_t status(SPIClass *bus,int cs,int busy){
    uint8_t tx[2]={cmdStatus,0},rx[2]={0,0};
    if(!waitBusy(busy)) return 0;
    static const SPISettings fast(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0);
    bus->beginTransaction(fast);
    gpio_set_level(gpio_num_t(cs),0);
    bus->transferBytes(tx,rx,2);
    gpio_set_level(gpio_num_t(cs),1);
    bus->endTransaction();
    return rx[1];
}
// liri21: stop only on a NEW request after the start. returnToMenu/ultraStopping can already be
// set when play() begins (USB command, menu state) and aborted every file after the first pulse.
struct StopCheck {
    bool menu0=false,stop0=false,armed=false;
    uint32_t touched=0;
    int64_t next=0;
    const char *why="";
    const std::function<bool()> *cancel = nullptr;
    void begin(){
        inputLock(); if (!cancel) EscPress=false; inputUnlock();
        menu0=returnToMenu; stop0=ultraStopping();
        armed=false; touched=millis();
    }
    // S9: «Stopp» on the send screen. The finger of the 1.5 s hold must be gone for 250 ms first
    // (CST9217 drops single samples), then the first touch on the button stops.
    bool button(){
        const auto &c=UltraMeter::contact;
        const uint32_t now=millis();
        if(!c.down){if(now-touched>=250)armed=true;return false;}
        touched=now;
        return armed && c.fresh && !ultraOverlayBusy() && c.sx>=22 && c.sx<tftWidth-22 &&
            (stopTop ? c.sy>=stopTop : (c.sy>=tftHeight-97 && c.sy<tftHeight));
    }
    // Time based (20 ms), not per pulse count: 256 long pulses took seconds and lost the key press.
    bool poll(int64_t now){
        if(now<next) return false;
        next=now+20000;
        if(esp_task_wdt_status(nullptr)==ESP_OK) esp_task_wdt_reset();
        if(!ultraOverlayBusy()) previousMillis=millis();   // keep the screen with «Stopp» in front
        return hit();
    }
    bool hit(){
        if(cancel && (*cancel)()){why="Fernbedienung";return true;}
        if(EscPress){why="Taste";return true;}
        if(!stop0 && ultraStopping()){why="Stopp";return true;}
        if(!menu0 && returnToMenu){why="Menue";return true;}
        if(button()){why="Stopp";return true;}
        return false;
    }
};
// Feed the task watchdog only if this task is subscribed (USB runs in the serial task).
static void feedWdt(){ if(esp_task_wdt_status(nullptr)==ESP_OK) esp_task_wdt_reset(); }
// 25.12.2026: long file work must let the idle task run, its watchdog restarts the watch after 5 s
static void breathe(){ static uint32_t last=0; feedWdt(); if(millis()-last>200){ delay(2); last=millis(); } }
// 25.12.2026: between two edges the send loop sleeps; a hardware timer wakes it 90 µs before the next one and
// only the rest is spent waiting actively. So the loop may run above every other task of its core, and touch,
// «Stopp» and the cursor still get their time. Without a free timer it waits actively as before.
struct EdgeAlarm {
    hw_timer_t *t=nullptr;
    static constexpr int64_t lead=90,least=260;
    static void ARDUINO_ISR_ATTR ring(void *task){
        BaseType_t up=pdFALSE;
        vTaskNotifyGiveFromISR(static_cast<TaskHandle_t>(task),&up);
        if(up)portYIELD_FROM_ISR();
    }
    EdgeAlarm(){t=timerBegin(1000000);if(t)timerAttachInterruptArg(t,ring,xTaskGetCurrentTaskHandle());}
    ~EdgeAlarm(){if(t)timerEnd(t);}
    void sleepUntil(int64_t due){
        const int64_t left=due-esp_timer_get_time();
        if(!t || left<least)return;
        ulTaskNotifyTake(pdTRUE,0);
        timerRestart(t);
        timerAlarm(t,uint64_t(left-lead),false,0);
        ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(60));
    }
};
// Runs inside withRadio. Plan already validated (band, pulse length); any total length.
static const char *play(Module &mod,SX1262 &radio,const UltraSubRaw::Plan &p,uint32_t hz,bool dry,Stats &st, const std::function<bool()> &cancel = {}){
    SPIClass *bus=UltraMeter::meterBus;
    const int cs=bruceConfigPins.LoRa_bus.cs,busy=getLoraBusyPin();
    if(!bus) return "SPI nicht bereit";
    if(!UltraSubRaw::txAllowed(hz,p.dev)) return "Frequenz gesperrt";   // the only way to send a file ends here
    ConfigFSK_t cfg;
    // SetFs out of TX waits up to 3 modem bits (measured 24.12.: 4,8 kBd = 600 us per edge), so use the fastest clock.
    cfg.frequency=hz/1e6f;cfg.bitRate=300.0f;cfg.frequencyDeviation=5.0f;
    cfg.receiverBandwidth=156.2f;cfg.preambleLength=16;cfg.power=powerDbm;
    if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE) return "SX1262 fehlt";
    if(radio.setFrequency(hz/1e6f)!=RADIOLIB_ERR_NONE) return "Frequenzfehler";
    if(!prepareBoardLoRaRadio()) return "Antenne prüfen";
    if(radio.setOutputPower(powerDbm)!=RADIOLIB_ERR_NONE) return "TX-Pegel Fehler";
    const uint8_t txp[]={cmdTxParams,uint8_t(powerDbm),rampCode};
    const uint8_t fs[]={cmdFs},cw[]={cmdCw};
    if(!command(bus,cs,busy,txp,3) || !command(bus,cs,busy,fs,1)) return "SPI Fehler";
    // S11: the first SetFs after standby starts the TCXO (RadioLib setTCXO: 5 ms, BUSY high). Wait here,
    // before t0 is set; otherwise the first ~3 ms of the plan are squeezed together.
    const int64_t fsAt=esp_timer_get_time();
    if(!waitBusy(busy)) return "SX1262 antwortet nicht";
    st.readyUs=uint32_t(esp_timer_get_time()-fsAt);
    auto &sh=UltraTx::shared();
    auto &budget=sh.at(hz);
    if(sh.busy.test_and_set()) return "Funk belegt";
    struct Release { ~Release(){UltraTx::shared().busy.clear();} } release;
    if(!dry){
        // liri24: charge the carrier-on time (ETSI duty cycle), not the whole file span.
        const uint32_t wait=budget.wait(esp_timer_get_time(),UltraSubRaw::carrierUs(p),true);
        if(wait==UINT32_MAX) return "Zu lang zum Senden";
        if(wait){
            snprintf(sh.reason,sizeof(sh.reason),"Warte %lu s",(unsigned long)wait);
            return sh.reason;
        }
    }
    const uint8_t *on=dry?fs:cw;
    // FSK: the carrier stays on and changes its frequency by register (measured: 18 us, MESSWERTE.md §5).
    // Only a pause of 20 ms or more switches it off (between two messages).
    using UltraSubRaw::toneOffUs;
    uint8_t tone[2][7];
    for(int i=0;i<2;++i){
        const uint32_t frf=uint32_t((uint64_t(hz+(i?p.dev:-p.dev))<<25)/32000000ULL);
        const uint8_t t[7]={RADIOLIB_SX126X_CMD_WRITE_REGISTER,0x08,0x8B,uint8_t(frf>>24),uint8_t(frf>>16),uint8_t(frf>>8),uint8_t(frf)};
        memcpy(tone[i],t,7);
    }
    bool carrier=false;
    StopCheck stop;
    if (cancel) stop.cancel = &cancel;
    stop.begin();
    if (cancel && cancel()) return "Abbruch";
    feedWdt();
    EdgeAlarm alarm;
    const UBaseType_t prio=uxTaskPriorityGet(nullptr);
    // 25.12.2026: above the display refresh and the input task (measured with the running cursor: single edges
    // up to 1 ms late at priority 2). They run while the loop sleeps (EdgeAlarm).
    constexpr UBaseType_t playPrio=18;
    if(prio<playPrio) vTaskPrioritySet(nullptr,playPrio);
    const int64_t t0=esp_timer_get_time()+2000;
    int64_t target=t0;
    liveT0=t0;
    bool ok=true;
    // Sleep in slices of 50 ms until 20 ms before target, so Stop also works inside a long
    // pause or carrier (also the last one). false = stopped.
    auto rest=[&](int64_t &now){
        while(target-now>20000){
            const int64_t ms=(target-now)/1000-3;
            delay(uint32_t(ms<50?ms:50));
            now=esp_timer_get_time();
            if(stop.poll(now)) return false;
        }
        return true;
    };
    for(size_t k=0;k<p.n && ok;++k){
        const int32_t v=!k && p.first?p.first:p.seg[k];
        const uint32_t d=v>0?uint32_t(v):uint32_t(-int64_t(v));
        // Long pauses: sleep most of it so idle tasks and the watchdog run.
        int64_t now=esp_timer_get_time();
        if(!rest(now)){st.aborted=true;break;}
        const bool off=v<0 && (!p.dev || d>=toneOffUs);
        const int64_t due=off?target+min(offLagUs,d/2):target;
        alarm.sleepUntil(due);
        while((now=esp_timer_get_time())<due){}
        const uint32_t late=uint32_t(now-due);
        if(p.dev && !off)ok=command(bus,cs,busy,tone[v>0],7);
        if(ok && (off || !p.dev || !carrier))ok=command(bus,cs,busy,off?fs:on,1);
        carrier=!off;
        const uint32_t took=uint32_t(esp_timer_get_time()-now);
        if(!ok){st.busyTimeout=true;break;}
        if(k==0 && !dry){
            st.txStatus=status(bus,cs,busy);
            if(((st.txStatus>>4)&7)!=6){ok=false;break;}   // chip mode must be TX
        }
        ++st.cmds;st.lateSum+=late;
        if(late>st.lateMax){st.lateMax=late;st.lateMaxAt=uint32_t(k);}
        if(late>50)++st.late50;
        if(took>st.busyMax)st.busyMax=took;
        target+=d;
        if(stop.poll(now)){st.aborted=true;break;}
    }
    // End of the last carrier, then PA off in every path.
    if(ok && !st.aborted){
        int64_t now=esp_timer_get_time();
        if(rest(now)) while(esp_timer_get_time()<target+offLagUs){}
        else st.aborted=true;
    }
    const bool ended=command(bus,cs,busy,fs,1);
    const int64_t end=esp_timer_get_time();
    liveT0=0;
    if(!dry) budget.finish(end);
    if(prio<playPrio) vTaskPrioritySet(nullptr,prio);
    feedWdt();
    st.ms=uint32_t((end-t0)/1000);
    Serial.printf("[SubTX] dev=%lu dry=%d hz=%lu dBm=%d segs=%u pulses=%lu spanUs=%llu onUs=%lu shortest=%lu short<100=%lu\n",
        (unsigned long)p.dev,int(dry),(unsigned long)hz,int(powerDbm),unsigned(p.n),(unsigned long)p.pulses,(unsigned long long)p.spanUs,
        (unsigned long)p.onUs,(unsigned long)p.shortest,(unsigned long)p.shortCount);
    Serial.printf("[SubTX] cmds=%lu lateAvg=%lu lateMax=%lu at=%lu late>50=%lu cmdMax=%lu ready=%lu ms=%lu status=%02X abort=%d why=%s start(menu=%d stop=%d) busyTO=%d off=%d\n",
        (unsigned long)st.cmds,(unsigned long)(st.cmds?st.lateSum/st.cmds:0),(unsigned long)st.lateMax,(unsigned long)st.lateMaxAt,
        (unsigned long)st.late50,(unsigned long)st.busyMax,(unsigned long)st.readyUs,(unsigned long)st.ms,unsigned(st.txStatus),int(st.aborted),st.aborted?stop.why:"-",int(stop.menu0),int(stop.stop0),int(st.busyTimeout),int(ended));
    if(!ended) return "Funkstopp prüfen";
    if(st.busyTimeout) return "SX1262 antwortet nicht";
    if(!ok) return "TX startet nicht";
    if(st.aborted){
        snprintf(UltraTx::shared().reason,sizeof(UltraTx::shared().reason),"Abbruch: %s",stop.why);
        return UltraTx::shared().reason;
    }
    return nullptr;
}
struct Loaded {
    UltraSubRaw::Plan plan;
    ~Loaded(){free(plan.seg);}
};
static const char *prepare(const uint8_t *data,size_t n,const UltraSub::Summary &meta,Loaded &l){
    // 28.12.2026: Key-/Protokoll-Datei (Protocol: != RAW) -> Bruce-Encoder erzeugt die Impulse,
    // danach derselbe Player und dieselbe Band-Pruefung wie bei RAW.
    if(!meta.raw) return UltraSubKey::build(data,n,meta,l.plan);
    const size_t cap=UltraSubRaw::room(data,n);
    l.plan.seg=(int32_t*)heap_caps_malloc(cap*sizeof(int32_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!l.plan.seg) return "RAM fehlt";
    l.plan.cap=cap;
    return UltraSubRaw::build(data,n,meta,l.plan);
}
// 25.12.2026: files of any length. Above 512 KB the text is read in pieces and only the times stay in memory
// (4 bytes per pulse or pause); before, 2 MB was the limit and the text took memory as well.
constexpr size_t streamFrom=512*1024;
static const char *loadFile(File &f,UltraSub::Summary &meta,Loaded &l,bool anyBand){
    const size_t n=f.size();
    if(!n) return "Datei leer";
    if(n<=streamFrom){
        uint8_t *buf=UltraMeter::fileBuffer(n);
        if(!buf) return "RAM fehlt";
        struct Free { uint8_t *p; ~Free(){free(p);} } release{buf};
        if(f.read(buf,n)!=n) return "SD Lesefehler";
        if(const char *err=UltraSub::inspect(buf,n,meta)) return err;
        UltraSub::Summary use=meta;
        return prepare(buf,n,use,l);
    }
    constexpr size_t part=16384;
    uint8_t *buf=static_cast<uint8_t*>(malloc(part+16));
    if(!buf) return "RAM fehlt";
    struct Free { uint8_t *p; ~Free(){free(p);} } release{buf};
    void *mem=malloc(sizeof(UltraSubRaw::Stream));      // 4 KB header buffer: not on the task stack
    if(!mem) return "RAM fehlt";
    struct Free2 { void *p; ~Free2(){free(p);} } release2{mem};
    UltraSubRaw::Stream &s=*new(mem) UltraSubRaw::Stream(l.plan,n,[](void *p,size_t k)->void*{return heap_caps_realloc(p,k,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);});
    for(size_t at=0;at<n;){
        const size_t k=min(part,n-at);
        if(f.read(buf,k)!=k) return "SD Lesefehler";
        if(const char *err=s.feed(buf,k,at+k==n)) return err;
        at+=k;
        breathe();
    }
    meta=s.meta;
    return nullptr;
}
static void paint(const String &name,uint32_t hz,const UltraSubRaw::Plan &p,unsigned percent,uint32_t waitS=0,bool live=false){
    using namespace UltraMeter;
    GuitionCanvasGuard frame;
    const int w=tftWidth,h=tftHeight,cx=w/2;
    char a[32],b[32],c[32];
    snprintf(a,sizeof(a),"%lu,%03lu MHz",(unsigned long)(hz/1000000),(unsigned long)(hz%1000000/1000));
    const bool fsk=p.mod==UltraSubRaw::Fsk;
    snprintf(b,sizeof(b),fsk?"FSK RAW   %lu Impulse":"OOK RAW   %lu Impulse",(unsigned long)p.pulses);
    snprintf(c,sizeof(c),"Dauer %lu,%lu s",(unsigned long)(p.spanUs/1000000),(unsigned long)(p.spanUs%1000000/100000));
    tft.fillScreen(0);
    ultraText(name.c_str(),cx,39,w-90,radioAccent(),0);
    const int top=(h-374)/2+69;
    tft.fillRoundRect(34,top,w-68,154,20,SparkUI::menu().surface);
    ultraText(a,cx,top+29,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText(b,cx,top+61,w-90,SparkUI::menu().secondary,SparkUI::menu().surface);
    ultraText(c,cx,top+93,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText("Intern   +10 dBm",cx,top+126,w-90,orange,SparkUI::menu().surface);
    if(waitS){
        // liri24: send pause (1 % rule) visible before the hold instead of a late «Warte x s».
        char t[24];
        snprintf(t,sizeof(t),"Bereit in %lu:%02lu",(unsigned long)(waitS/60),(unsigned long)(waitS%60));
        ultraText(hz<500000000?"Sendepause 10 %-Regel":"Sendepause 1 %-Regel",cx,h-122,w-90,SparkUI::menu().secondary,0);
        tft.fillRoundRect(34,h-85,w-68,68,24,SparkUI::menu().surface);
        ultraText(t,cx,h-51,w-100,SparkUI::menu().text,SparkUI::menu().surface);
        return;
    }
    ultraText(live?"Sendet ...":"Einmal senden",cx,h-122,w-90,live?orange:SparkUI::menu().secondary,0);
    tft.fillRoundRect(34,h-85,w-68,68,24,SparkUI::menu().active);
    tft.drawRoundRect(34,h-85,w-68,68,24,radioAccent());
    ultraText(live?"Stopp":"1,5 s halten",cx,h-51,w-100,radioAccent(),SparkUI::menu().active);
    if(percent) tft.fillRoundRect(52,h-32,max(6,int((w-104)*percent/100)),6,3,radioAccent());
}
// liri24: seconds until the shared budget allows this plan (0 = now, UINT32_MAX = play reports).
static uint32_t waitSeconds(const UltraSubRaw::Plan &p,uint32_t hz){
    return UltraTx::shared().at(hz).wait(esp_timer_get_time(),UltraSubRaw::carrierUs(p),false);
}
// liri24: countdown screen until the budget allows the send. false = cancelled (key/menu).
static bool waitReady(const String &name,uint32_t hz,const UltraSubRaw::Plan &p){
    uint32_t w=waitSeconds(p,hz),shown=0;
    if(!w || w==UINT32_MAX) return true;
    Serial.printf("[SubTX] wait=%lu s onUs=%lu\n",(unsigned long)w,(unsigned long)p.onUs);
    ultraToolStatus("Sendepause");
    while(w && w!=UINT32_MAX){
        if(w!=shown){paint(name,hz,p,0,w);shown=w;}
        inputLock();
        const bool cancel=EscPress || SelPress || NextPagePress || PrevPagePress;
        EscPress=false;SelPress=false;NextPagePress=false;PrevPagePress=false;
        touchPoint.Clear();AnyKeyPress=false;SerialCmdPress=false;
        inputUnlock();
        if(cancel || UltraSend::stopped()) return false;
        delay(100);
        w=waitSeconds(p,hz);
    }
    return true;
}
static volatile bool dryScreen=false;   // USB test "nav subscreen": the next send screen radiates nothing
static void open(Loaded &l,const UltraSub::Summary &meta,const String &name){
    const bool dry=dryScreen; dryScreen=false;
    bool sent=false;
    Stats st;
    UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char *{
        if(!waitReady(name,meta.hz,l.plan)) return nullptr;
        if(!UltraSend::confirmWith("Senden .sub",[&](unsigned pct){paint(name,meta.hz,l.plan,pct);})) return nullptr;
        paint(name,meta.hz,l.plan,0,0,true);
        const char *err=play(mod,radio,l.plan,meta.hz,dry,st);
        sent=!err;
        return err;
    });
    if(sent && !UltraSend::stopped()){
        ultraToolStatus("Gesendet");
        char done[32];
        snprintf(done,sizeof(done),"Gesendet %lu,%lu s",(unsigned long)(st.ms/1000),(unsigned long)(st.ms%1000/100));
        displaySuccess(done,false);
        for(int i=0;i<50 && !UltraSend::stopped();++i) delay(20);
    }
}
// USB test: "nav subdry:<path>" (nothing radiated) / "nav subtx:<path>" (real, budget applies).
static void usb(const String &path,bool dry){
    if(!setupSdCard()){Serial.println("[SubTX] SD fehlt");return;}
    File f=SD.open(path,FILE_READ);
    if(!f || f.isDirectory()){Serial.println("[SubTX] Datei fehlt");return;}
    const size_t n=f.size();
    UltraSub::Summary meta;
    Loaded l;
    const char *err=loadFile(f,meta,l,false);
    f.close();
    Serial.printf("[SubTX] file=%s bytes=%u hz=%lu preset=%s raw=%d inspect=%s\n",path.c_str(),unsigned(n),
        (unsigned long)meta.hz,meta.preset,int(meta.raw),err?err:"ok");
    Serial.printf("[SubTX] plan=%s wait=%lu s onUs=%lu spanUs=%llu\n",err?err:"ok",
        err?0UL:(unsigned long)waitSeconds(l.plan,meta.hz),(unsigned long)l.plan.onUs,(unsigned long long)l.plan.spanUs);
    if(err) return;
    Stats st;
    const char *res="Funk belegt";
    UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char *{
        res=play(mod,radio,l.plan,meta.hz,dry,st);
        return res;
    });
    Serial.printf("[SubTX] result=%s\n",res?res:"ok");
}
// liri22 · Dateimanager → «Subghz Tx» on the Ultra: same screen and checks as Datei öffnen → Senden
// (the Bruce single-pin RF path has no hardware here and reported "Sent" without sending).
static void fromFile(FS &fs,const String &path){
    File f=fs.open(path,FILE_READ);
    if(!f || f.isDirectory()){if(f)f.close();displayError("Datei fehlt",true);return;}
    const size_t n=f.size();
    UltraSub::Summary meta;
    Loaded l;
    const char *err=loadFile(f,meta,l,false);
    f.close();
    Serial.printf("[SubTX] filemenu=%s bytes=%u hz=%lu inspect=%s\n",path.c_str(),unsigned(n),
        (unsigned long)meta.hz,err?err:"ok");
    if(err){displayError(err,true);return;}
    open(l,meta,path.substring(path.lastIndexOf('/')+1));
}
} // namespace UltraSubTx
static void ultraDpFile(FS &fs,const String &path);   // ultra_dplus.inc
static void ultraDpDry();
void ultraSubDryScreen(){ UltraSubTx::dryScreen=true; ultraDpDry(); Serial.println("[SubTX] next send screen: dry"); }
void ultraSubTxUsb(const String &path,bool dry){ UltraSubTx::usb(path,dry); }
// liri23 · Signalmesser OOK: same confirm screen (1.5 s hold) and play() as Datei öffnen → Senden,
// inside the radio session the meter already owns. Returns nullptr after a complete send.
const char *ultraLiveSend(Module &mod,SX1262 &radio,const char *path){
    File f=SD.open(path,FILE_READ);
    if(!f || f.isDirectory()){if(f)f.close();return "Datei fehlt";}
    UltraSub::Summary meta;
    UltraSubTx::Loaded l;
    const char *err=UltraSubTx::loadFile(f,meta,l,false);
    f.close();
    if(err)return err;
    const char *leaf=strrchr(path,'/');leaf=leaf?leaf+1:path;
    const String name(leaf);
    if(!UltraSubTx::waitReady(name,meta.hz,l.plan)) return "Nicht gesendet";
    if(!UltraSend::confirmWith("Senden .sub",[&](unsigned pct){UltraSubTx::paint(name,meta.hz,l.plan,pct);}))
        return "Nicht gesendet";
    UltraSubTx::paint(name,meta.hz,l.plan,0,0,true);
    UltraSubTx::Stats st;
    return UltraSubTx::play(mod,radio,l.plan,meta.hz,false,st);
}
void ultraSubTxFile(FS &fs,const String &path){ ultraDpFile(fs,path); }

void ultraSubContact(bool down,int x,int y,bool usable,bool awake){
    const uint32_t now=millis();
    UltraSend::hold.sample(down,x,y,awake,now);
    UltraMeter::contact.sample(down,x,y,awake,now);
}
