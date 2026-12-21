#include "ultra_tx.h"
#include "esp_task_wdt.h"
namespace UltraSend {
using UltraPacket::bytes;
constexpr uint32_t holdMs=1500, timeoutMs=15000;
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
    ultraText(title,cx,39,w-90,mint,0);
    const int top=(h-374)/2+69;
    tft.fillRoundRect(34,top,w-68,154,20,slate);
    ultraText("Profil 1   868,3 MHz",cx,top+29,w-90,white,slate);
    ultraText("LoRa   SF9   125 kHz",cx,top+61,w-90,muted,slate);
    ultraText("23 Bytes   255 ms",cx,top+93,w-90,white,slate);
    ultraText("Intern   -9 dBm",cx,top+126,w-90,orange,slate);
    ultraText("Einmal senden",cx,h-122,w-90,muted,0);
    tft.fillRoundRect(34,h-85,w-68,68,24,sea);
    tft.drawRoundRect(34,h-85,w-68,68,24,mint);
    ultraText("1,5 s halten",cx,h-51,w-100,mint,sea);
    if(percent) tft.fillRoundRect(52,h-32,max(6,int((w-104)*percent/100)),6,3,mint);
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
    uint8_t readback[bytes]={};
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
    uint8_t packet[bytes];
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
    });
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
namespace UltraSubTx {
constexpr int8_t powerDbm=10;          // 10 mW at the chip; band limit 25 mW ERP (868.0-868.6)
constexpr uint8_t rampCode=0x01;       // SX126x SetTxParams ramp 20 µs (RadioLib default 200 µs)
constexpr uint8_t cmdFs=0xC1,cmdCw=0xD1,cmdTxParams=0x8E,cmdStatus=0xC0;
struct Stats {
    uint32_t lateMax=0,lateMaxAt=0,busyMax=0,cmds=0,late50=0,ms=0;
    uint64_t lateSum=0;
    bool aborted=false,busyTimeout=false;
    uint8_t txStatus=0;
};
static bool waitBusy(int busy){
    int spin=0;
    while(gpio_get_level(gpio_num_t(busy))){ if(++spin>200000) return false; }
    return true;
}
static bool command(SPIClass *bus,int cs,int busy,const uint8_t *d,size_t n){
    if(!waitBusy(busy)) return false;
    static const SPISettings fast(8000000,MSBFIRST,SPI_MODE0);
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
    static const SPISettings fast(8000000,MSBFIRST,SPI_MODE0);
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
    bool menu0=false,stop0=false;
    const char *why="";
    void begin(){
        inputLock(); EscPress=false; inputUnlock();
        menu0=returnToMenu; stop0=ultraStopping();
    }
    bool hit(){
        if(EscPress){why="Taste";return true;}
        if(!stop0 && ultraStopping()){why="Stopp";return true;}
        if(!menu0 && returnToMenu){why="Menue";return true;}
        return false;
    }
};
// Feed the task watchdog only if this task is subscribed (USB runs in the serial task).
static void feedWdt(){ if(esp_task_wdt_status(nullptr)==ESP_OK) esp_task_wdt_reset(); }
// Runs inside withRadio. Plan already validated (band, lengths, span <= 10 s).
static const char *play(Module &mod,SX1262 &radio,const UltraSubRaw::Plan &p,uint32_t hz,bool dry,Stats &st){
    SPIClass *bus=UltraMeter::meterBus;
    const int cs=bruceConfigPins.LoRa_bus.cs,busy=getLoraBusyPin();
    if(!bus) return "SPI nicht bereit";
    if(hz<UltraSubRaw::minHz || hz>UltraSubRaw::maxHz) return "Frequenz gesperrt";
    ConfigFSK_t cfg;
    cfg.frequency=hz/1e6f;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;
    cfg.receiverBandwidth=156.2f;cfg.preambleLength=16;cfg.power=-9;
    if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE) return "SX1262 fehlt";
    if(radio.setFrequency(hz/1e6f)!=RADIOLIB_ERR_NONE) return "Frequenzfehler";
    if(!prepareBoardLoRaRadio()) return "Antenne prüfen";
    if(radio.setOutputPower(powerDbm)!=RADIOLIB_ERR_NONE) return "TX-Pegel Fehler";
    const uint8_t txp[]={cmdTxParams,uint8_t(powerDbm),rampCode};
    const uint8_t fs[]={cmdFs},cw[]={cmdCw};
    if(!command(bus,cs,busy,txp,3) || !command(bus,cs,busy,fs,1)) return "SPI Fehler";
    auto &sh=UltraTx::shared();
    if(sh.busy.test_and_set()) return "Funk belegt";
    struct Release { ~Release(){UltraTx::shared().busy.clear();} } release;
    if(!dry){
        // liri24: charge the carrier-on time (ETSI duty cycle), not the whole file span.
        const uint32_t wait=sh.budget.wait(esp_timer_get_time(),p.onUs,true);
        if(wait==UINT32_MAX) return "Zeitfehler";
        if(wait){
            snprintf(sh.reason,sizeof(sh.reason),"Warte %lu s",(unsigned long)wait);
            return sh.reason;
        }
    }
    const uint8_t *on=dry?fs:cw;
    StopCheck stop;
    stop.begin();
    feedWdt();
    const UBaseType_t prio=uxTaskPriorityGet(nullptr);
    if(prio<2) vTaskPrioritySet(nullptr,2);
    const int64_t t0=esp_timer_get_time()+2000;
    int64_t target=t0;
    bool ok=true;
    for(size_t k=0;k<p.n && ok;++k){
        const int32_t v=p.seg[k];
        const uint32_t d=v>0?uint32_t(v):uint32_t(-int64_t(v));
        // Long pauses: sleep most of it so idle tasks and the watchdog run.
        int64_t now=esp_timer_get_time();
        if(target-now>20000){
            delay(uint32_t((target-now)/1000)-3);
            feedWdt();
            if(stop.hit()){st.aborted=true;break;}
        }
        while((now=esp_timer_get_time())<target){}
        const uint32_t late=uint32_t(now-target);
        ok=command(bus,cs,busy,v>0?on:fs,1);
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
        if(!(k&255) && stop.hit()){st.aborted=true;break;}
    }
    // End of the last carrier, then PA off in every path.
    if(ok && !st.aborted) while(esp_timer_get_time()<target){}
    const bool off=command(bus,cs,busy,fs,1);
    const int64_t end=esp_timer_get_time();
    if(!dry) sh.budget.finish(end);
    if(prio<2) vTaskPrioritySet(nullptr,prio);
    feedWdt();
    st.ms=uint32_t((end-t0)/1000);
    Serial.printf("[SubTX] dry=%d hz=%lu dBm=%d segs=%u pulses=%lu spanUs=%lu onUs=%lu shortest=%lu short<100=%lu\n",
        int(dry),(unsigned long)hz,int(powerDbm),unsigned(p.n),(unsigned long)p.pulses,(unsigned long)p.spanUs,
        (unsigned long)p.onUs,(unsigned long)p.shortest,(unsigned long)p.shortCount);
    Serial.printf("[SubTX] cmds=%lu lateAvg=%lu lateMax=%lu at=%lu late>50=%lu cmdMax=%lu ms=%lu status=%02X abort=%d why=%s start(menu=%d stop=%d) busyTO=%d off=%d\n",
        (unsigned long)st.cmds,(unsigned long)(st.cmds?st.lateSum/st.cmds:0),(unsigned long)st.lateMax,(unsigned long)st.lateMaxAt,
        (unsigned long)st.late50,(unsigned long)st.busyMax,(unsigned long)st.ms,unsigned(st.txStatus),int(st.aborted),st.aborted?stop.why:"-",int(stop.menu0),int(stop.stop0),int(st.busyTimeout),int(off));
    if(!off) return "Funkstopp prüfen";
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
    const size_t cap=n/2+8;   // every value needs at least 2 bytes ("1 ")
    l.plan.seg=(int32_t*)heap_caps_malloc(cap*sizeof(int32_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!l.plan.seg) return "RAM fehlt";
    l.plan.cap=cap;
    return UltraSubRaw::build(data,n,meta,l.plan);
}
static void paint(const String &name,uint32_t hz,const UltraSubRaw::Plan &p,unsigned percent,uint32_t waitS=0){
    using namespace UltraMeter;
    GuitionCanvasGuard frame;
    const int w=tftWidth,h=tftHeight,cx=w/2;
    char a[32],b[32],c[32];
    snprintf(a,sizeof(a),"%lu,%03lu MHz",(unsigned long)(hz/1000000),(unsigned long)(hz%1000000/1000));
    snprintf(b,sizeof(b),"OOK RAW   %lu Impulse",(unsigned long)p.pulses);
    snprintf(c,sizeof(c),"Dauer %lu,%lu s",(unsigned long)(p.spanUs/1000000),(unsigned long)(p.spanUs%1000000/100000));
    tft.fillScreen(0);
    ultraText(name.c_str(),cx,39,w-90,mint,0);
    const int top=(h-374)/2+69;
    tft.fillRoundRect(34,top,w-68,154,20,slate);
    ultraText(a,cx,top+29,w-90,white,slate);
    ultraText(b,cx,top+61,w-90,muted,slate);
    ultraText(c,cx,top+93,w-90,white,slate);
    ultraText("Intern   +10 dBm",cx,top+126,w-90,orange,slate);
    if(waitS){
        // liri24: send pause (1 % rule) visible before the hold instead of a late «Warte x s».
        char t[24];
        snprintf(t,sizeof(t),"Bereit in %lu:%02lu",(unsigned long)(waitS/60),(unsigned long)(waitS%60));
        ultraText("Sendepause 1 %-Regel",cx,h-122,w-90,muted,0);
        tft.fillRoundRect(34,h-85,w-68,68,24,slate);
        ultraText(t,cx,h-51,w-100,white,slate);
        return;
    }
    ultraText("Einmal senden",cx,h-122,w-90,muted,0);
    tft.fillRoundRect(34,h-85,w-68,68,24,sea);
    tft.drawRoundRect(34,h-85,w-68,68,24,mint);
    ultraText("1,5 s halten",cx,h-51,w-100,mint,sea);
    if(percent) tft.fillRoundRect(52,h-32,max(6,int((w-104)*percent/100)),6,3,mint);
}
// liri24: seconds until the shared budget allows this plan (0 = now, UINT32_MAX = play reports).
static uint32_t waitSeconds(const UltraSubRaw::Plan &p){
    return UltraTx::shared().budget.wait(esp_timer_get_time(),p.onUs,false);
}
// liri24: countdown screen until the budget allows the send. false = cancelled (key/menu).
static bool waitReady(const String &name,uint32_t hz,const UltraSubRaw::Plan &p){
    uint32_t w=waitSeconds(p),shown=0;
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
        w=waitSeconds(p);
    }
    return true;
}
static void open(const uint8_t *data,size_t n,const UltraSub::Summary &meta,const String &name){
    Loaded l;
    if(const char *err=prepare(data,n,meta,l)){displayError(err,true);return;}
    bool sent=false;
    Stats st;
    UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char *{
        if(!waitReady(name,meta.hz,l.plan)) return nullptr;
        if(!UltraSend::confirmWith("Senden .sub",[&](unsigned pct){paint(name,meta.hz,l.plan,pct);})) return nullptr;
        { GuitionCanvasGuard frame; tft.fillScreen(0);
          ultraText("Sendet ...",tftWidth/2,tftHeight/2,tftWidth-90,UltraMeter::orange,0); }
        const char *err=play(mod,radio,l.plan,meta.hz,false,st);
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
    if(!n || n>UltraSub::maxBytes){f.close();Serial.println("[SubTX] Groesse");return;}
    uint8_t *buf=(uint8_t*)heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!buf){f.close();Serial.println("[SubTX] RAM");return;}
    struct Free { uint8_t *p; ~Free(){free(p);} } release{buf};
    const bool read=f.read(buf,n)==n;
    f.close();
    UltraSub::Summary meta;
    const char *err=read?UltraSub::inspect(buf,n,meta):"SD Lesefehler";
    Serial.printf("[SubTX] file=%s bytes=%u hz=%lu preset=%s raw=%d inspect=%s\n",path.c_str(),unsigned(n),
        (unsigned long)meta.hz,meta.preset,int(meta.raw),err?err:"ok");
    if(err) return;
    Loaded l;
    err=prepare(buf,n,meta,l);
    Serial.printf("[SubTX] plan=%s wait=%lu s onUs=%lu spanUs=%lu\n",err?err:"ok",
        err?0UL:(unsigned long)waitSeconds(l.plan),(unsigned long)l.plan.onUs,(unsigned long)l.plan.spanUs);
    if(err) return;
    Stats st;
    const char *res=nullptr;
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
    if(!n || n>UltraSub::maxBytes){f.close();displayError("Datei zu gross",true);return;}
    uint8_t *buf=(uint8_t*)heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!buf){f.close();displayError("RAM fehlt",true);return;}
    struct Free { uint8_t *p; ~Free(){free(p);} } release{buf};
    const bool read=f.read(buf,n)==n;
    f.close();
    UltraSub::Summary meta;
    const char *err=read?UltraSub::inspect(buf,n,meta):"SD Lesefehler";
    Serial.printf("[SubTX] filemenu=%s bytes=%u hz=%lu inspect=%s\n",path.c_str(),unsigned(n),
        (unsigned long)meta.hz,err?err:"ok");
    if(err){displayError(err,true);return;}
    open(buf,n,meta,path.substring(path.lastIndexOf('/')+1));
}
} // namespace UltraSubTx
void ultraSubTxUsb(const String &path,bool dry){ UltraSubTx::usb(path,dry); }
// liri23 · Signalmesser OOK: same confirm screen (1.5 s hold) and play() as Datei öffnen → Senden,
// inside the radio session the meter already owns. Returns nullptr after a complete send.
const char *ultraLiveSend(Module &mod,SX1262 &radio,const char *path){
    File f=SD.open(path,FILE_READ);
    if(!f || f.isDirectory()){if(f)f.close();return "Datei fehlt";}
    const size_t n=f.size();
    if(!n || n>UltraSub::maxBytes){f.close();return "Datei zu gross";}
    uint8_t *buf=(uint8_t*)heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!buf){f.close();return "RAM fehlt";}
    struct Free { uint8_t *p; ~Free(){free(p);} } release{buf};
    const bool read=f.read(buf,n)==n;
    f.close();
    UltraSub::Summary meta;
    if(const char *err=read?UltraSub::inspect(buf,n,meta):"SD Lesefehler")return err;
    UltraSubTx::Loaded l;
    if(const char *err=UltraSubTx::prepare(buf,n,meta,l))return err;
    const char *leaf=strrchr(path,'/');leaf=leaf?leaf+1:path;
    const String name(leaf);
    if(!UltraSubTx::waitReady(name,meta.hz,l.plan)) return "Nicht gesendet";
    if(!UltraSend::confirmWith("Senden .sub",[&](unsigned pct){UltraSubTx::paint(name,meta.hz,l.plan,pct);}))
        return "Nicht gesendet";
    { GuitionCanvasGuard frame; tft.fillScreen(0);
      ultraText("Sendet ...",tftWidth/2,tftHeight/2,tftWidth-90,UltraMeter::orange,0); }
    UltraSubTx::Stats st;
    return UltraSubTx::play(mod,radio,l.plan,meta.hz,false,st);
}
void ultraSubTxFile(FS &fs,const String &path){ UltraSubTx::fromFile(fs,path); }

void ultraSubContact(bool down,int x,int y,bool usable,bool awake){
    const uint32_t now=millis();
    UltraSend::hold.sample(down,x,y,awake,now);
    UltraMeter::contact.sample(down,x,y,awake,now);
}
