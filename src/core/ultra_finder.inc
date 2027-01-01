// Frequenzfinder (user 29.12.2026: «setze das um»). Included by ultra_sub.inc after ultra_dplus.inc. Receive only.
// Core 0: Scanner jumps over the chosen frequencies (~0.2 ms each) and finds the exact centre of a signal.
// Tool task: records there with the recorder of the Signalmesser, saves .sub + «Ohne Rauschen», goes on searching.
// Failure: SD missing -> recording is dropped with a line in the list; RAM missing -> text; choice file
// damaged -> 433 + 868; radio error -> text, MeshCore gets the chip back (RadioHold).
// Screens: only existing D+ lists until the design from Codex exists.
#include "ultra_finder.h"
#include <atomic>
extern std::atomic<bool> canvasPushing,canvasQuiet,canvasBusy,canvasListen;          // ardgfx.cpp
extern std::atomic<uint32_t> canvasQuietMs,canvasPushUs,canvasPushRows;
extern void ultraCore0Claim();                // ultra_stop.inc
extern void ultraHapticNews(int times);        // interface.cpp
extern volatile bool ultraBusWanted;extern volatile TaskHandle_t ultraBusYields;   // ultra_mem.cpp
extern volatile bool ultraRestOff;            // ultra_watch.inc: no resting face loop inside choose()
namespace UltraMeter {
namespace Finder {
using namespace UltraFinder;
constexpr float scanBw=467.0f;
static Choice choice;
static Learned know;                          // FF11: remembered senders, /SubGHz/Gemerkt.txt
struct Scanner {
    Plan plan;
    int *mem=nullptr;Floor *floors=nullptr;
    TaskHandle_t task=nullptr,owner=nullptr;  // owner: the tool task, it takes the hits
    volatile int hitState=0;                  // what it was doing then (eTaskState), for the log
    // FF16: the search goes on while a picture is made. Measured 31.12.2026 at 868 MHz: calculating disturbs up to -81 dBm,
    // the transfer to the panel up to -72 dBm, 433 MHz not at all. So meanwhile only louder signals count, and as soon as
    // one is there the picture has to wait (canvasQuiet) or is given up (hit). Other bands are not measured: as 868.
    static constexpr int calcRaw=152,panelRaw=148;            // -76, -74 dBm
    static bool clean(int khz){return khz>=430000 && khz<=440000;}
    volatile uint32_t guarded=0;              // looks that did not count for that reason
    volatile uint32_t hitN=0,hitSum=0;volatile bool stress=false;   // stress: USB test, invented hits at any moment
    volatile uint32_t hitWait=0;volatile int64_t hitAt=0;volatile int hitStage=0;     // µs until the tool task took a hit, longest
    volatile bool probe=false;                // USB test: levels while calculating / transferring / neither
    struct Level{uint32_t n=0,loud=0,sum=0;uint8_t top=255;} level[3][2];
    volatile bool stop=false,done=true,hit=false;   // hit: the scanner has left the bus and waits
    volatile int hitKHz=0,hitRaw=0,hitStep=0;
    volatile uint32_t looks=0,falseHits=0,fails=0,centreUs=0,side=0,combs=0,wides=0;volatile bool quick=false;
    volatile int cutKHz=0,cutRaw=0;           // last interference left out (comb or wide), for the log
    volatile bool hitFsk=false;               // never paused while measured: record as FSK at once
    volatile int width=0;                     // kHz of the last hit, 0 = not clear
    volatile int learned=-1,edge=0;           // index in know: a remembered sender, nothing was measured; middle by the edges
    volatile uint32_t aside=0,cals=0,calBad=0,calUs=0;// remembered sender heard while something else was measured; image calibrations
    int cal=0;                                // the receiver is calibrated for this frequency (kHz)
    int force=0;                              // USB test
    // FF15: the SD card is on the same bus. While the writer waits for it, the bus is opened for ~4 ms after every 20 ms of
    // listening. The SD library locks the bus per sector, so a gap is one window + one sector, far below a 130 ms preamble.
    static constexpr int64_t listenUs=20000;static constexpr int windowTicks=4;
    TaskHandle_t writer=nullptr;volatile bool *writing=nullptr;
    volatile uint32_t sdMax=0,sdSum=0,sdN=0,sdLong=0,sdWait=0;   // ..Wait: longest wait for the bus itself   // µs; sdLong: gaps above 50 ms
    SPIClass *bus=nullptr;int cs=-1,busy=-1;
    bool alloc(){
        if(!mem)mem=static_cast<int*>(heap_caps_malloc(Plan::maxGrid*sizeof(int),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        if(!floors)floors=static_cast<Floor*>(heap_caps_malloc(Plan::maxGrid*sizeof(Floor),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        return mem && floors;
    }
    static void loop(void *arg){
        Scanner &m=*static_cast<Scanner*>(arg);
        const SPISettings cfg(10000000,MSBFIRST,SPI_MODE0);
        volatile spi_dev_t *dev=*reinterpret_cast<volatile spi_dev_t**>(m.bus->bus());
        const uint32_t csBit=1u<<(m.cs&31),busyBit=1u<<(m.busy&31);
        volatile uint32_t *set=m.cs<32?&GPIO.out_w1ts:&GPIO.out1_w1ts.val,*clr=m.cs<32?&GPIO.out_w1tc:&GPIO.out1_w1tc.val;
        volatile uint32_t *in=m.busy<32?&GPIO.in:&GPIO.in1.val;
        auto wait=[&](){int spin=0;while((*in&busyBit) && ++spin<20000){}return spin<20000;};
        uint32_t settle=60;                   // measured: the level is right after 40-60 µs (467-kHz filter)
        auto look=[&](int khz)->uint8_t{
            const uint32_t frf=uint32_t((uint64_t(khz)*1000ULL<<25)/32000000ULL);
            if(!wait()){m.fails=m.fails+1;return 0;}
            dev->ms_dlen.ms_data_bitlen=39;
            *clr=csBit;
            dev->data_buf[0]=0x86u|(frf>>24)<<8|(frf>>16&255)<<16|(frf>>8&255)<<24;   // SetRfFrequency
            dev->data_buf[1]=frf&255;
            dev->cmd.update=1;while(dev->cmd.update){}
            dev->cmd.usr=1;while(dev->cmd.usr){}
            *set=csBit;
            dev->ms_dlen.ms_data_bitlen=23;
            const int64_t t0=esp_timer_get_time();
            while(esp_timer_get_time()-t0<settle){}
            uint8_t r[reads];
            for(int i=0;i<reads;++i){
                r[i]=0;
                if(!wait())continue;
                *clr=csBit;
                dev->data_buf[0]=RADIOLIB_SX126X_CMD_GET_RSSI_INST;
                dev->cmd.update=1;while(dev->cmd.update){}
                dev->cmd.usr=1;while(dev->cmd.usr){}
                const uint32_t w=dev->data_buf[0];
                *set=csBit;
                if(((w>>12)&7)==5)r[i]=uint8_t(w>>16);
            }
            const uint8_t v=lookLevel(r,reads);
            if(!v)m.fails=m.fails+1;
            m.looks=m.looks+1;
            return v;
        };
        auto send=[&](const uint8_t *b,int n){
            if(!wait()){m.fails=m.fails+1;return;}
            uint32_t w[3]={};memcpy(w,b,size_t(n));
            dev->ms_dlen.ms_data_bitlen=uint32_t(n)*8-1;
            *clr=csBit;
            for(int i=0;i<3;++i)dev->data_buf[i]=w[i];
            dev->cmd.update=1;while(dev->cmd.update){}
            dev->cmd.usr=1;while(dev->cmd.usr){}
            *set=csBit;
            const int64_t t0=esp_timer_get_time();while(esp_timer_get_time()-t0<2){}   // BUSY rises up to 600 ns later
        };
        // Filter 467 <-> 58.6 kHz: standby (crystal stays on), 4.8 kbit/s, no shaping, filter, 5 kHz deviation, receive.
        auto filter=[&](bool slim){
            const uint8_t stop[]={0x80,1},set[]={0x8B,0x03,0x41,0x55,0,uint8_t(slim?0x0C:0x09),0,0x14,0x7B},go[]={0x82,0xFF,0xFF,0xFF};
            send(stop,2);send(set,9);send(go,4);
            settle=slim?Fine::settleUs:60;
            const int64_t t0=esp_timer_get_time();while(esp_timer_get_time()-t0<400){}
        };
        // FF11 image calibration (as RadioLib calibrateImage): the receiver also hears a mirror frequency; how well that is
        // suppressed depends on a calibration per band. Until FF10 868 MHz was searched with the one for 433 MHz.
        auto calibrate=[&](int khz){
            const int f=khz/1000;uint8_t a,b;
            if(f>=902 && f<=928){a=0xE1;b=0xE9;}else if(f>=863 && f<=870){a=0xD7;b=0xDB;}else if(f>=779 && f<=787){a=0xC1;b=0xC5;}
            else if(f>=470 && f<=510){a=0x75;b=0x81;}else if(f>=430 && f<=440){a=0x6B;b=0x6F;}
            else{a=uint8_t((f-5)/4);b=uint8_t((f+8)/4);if(!(a&1))--a;if(!(b&1))++b;}
            const uint8_t stop[]={0x80,1},set1[]={0x98,a,b},go[]={0x82,0xFF,0xFF,0xFF};
            auto idle=[&](){const int64_t t=esp_timer_get_time();while(esp_timer_get_time()-t<2){}while((*in&busyBit) && esp_timer_get_time()-t<15000){}};
            const int64_t t0=esp_timer_get_time();
            send(stop,2);idle();send(set1,3);idle();
            if(wait()){                           // GetDeviceErrors, bit 4 = image calibration failed
                dev->ms_dlen.ms_data_bitlen=31;*clr=csBit;dev->data_buf[0]=0x17;
                dev->cmd.update=1;while(dev->cmd.update){}
                dev->cmd.usr=1;while(dev->cmd.usr){}
                const uint32_t w=dev->data_buf[0];*set=csBit;
                m.calBad=m.calBad+((w>>24&0x10)!=0);
            }
            send(go,4);idle();m.cal=khz;m.cals=m.cals+1;m.calUs=uint32_t(esp_timer_get_time()-t0);
            const int64_t t1=esp_timer_get_time();while(esp_timer_get_time()-t1<400){}
        };
        // While something else is measured (up to 0.25 s): every ~20 ms a look at the remembered senders.
        int away=-1,turn=0,here=0;uint8_t awayRaw=0;bool narrow=false;
        auto watch=[&](int khz)->uint8_t{
            if(away>=0)return 0;                  // the rest of the measurement is skipped
            if(!narrow && ++turn>=100){
                turn=0;
                for(int g=0;g<know.n && away<0;++g){
                    const int k=know.v[g].khz,s=m.stepOf[g];
                    if(s<0 || abs(k-here)<=Learned::wide)continue;
                    int n=0;uint8_t top=255;
                    for(int q=0;q<5 && (q<1 || n);++q){const uint8_t w=look(k);if(m.floors[s].fresh(w)){++n;top=min(top,w);}}
                    if(n>=3){away=g;awayRaw=top;}
                }
            }
            return away>=0?0:look(khz);
        };
        auto slim=[&](bool on){if(away<0 || !on){filter(on);narrow=on;}};
        auto report=[&](int khz,int raw,int step,int known){   // hands over to the recorder and waits
            m.hitKHz=khz;m.hitRaw=raw;m.hitStep=step;m.learned=known;m.force=0;
            m.bus->endTransaction();
            m.hitStage=UltraDp::stage;m.hitAt=esp_timer_get_time();
            m.hitState=int(eTaskGetState(m.owner));
            ultraBusWanted=true;              // FF17f: until the radio is set (toRadio)
            m.hit=true;
            // FF17e: wherever the tool task is (drawing, battery, start), it goes before the writer now, which may have inherited
            // up to 5 on the bus. The tool task lowers itself again once the radio is set; it never does while no hit is there.
            vTaskPrioritySet(m.owner,6);
            while(m.hit && !m.stop)vTaskDelay(1);
            if(!m.stop)m.bus->beginTransaction(cfg);
            return !m.stop;
        };
        m.bus->beginTransaction(cfg);
        int64_t rest=esp_timer_get_time(),relaxed=rest,opened=rest;
        bool hushed=false;int64_t noisy=0,nextFake=0;canvasListen=true;
        while(!m.stop){
            if(hushed){hushed=false;canvasQuiet=false;}
            if(m.stress && esp_timer_get_time()>=nextFake){
                nextFake=esp_timer_get_time()+150000+esp_random()%300000;
                if(know.n && m.stepOf[0]>=0){canvasQuietMs=millis();canvasQuiet=true;hushed=true;m.quick=true;m.hitFsk=know.v[0].fsk;m.width=0;m.centreUs=0;m.edge=0;
                    if(!report(know.v[0].khz,170,m.stepOf[0],0))break;
                    rest=esp_timer_get_time();continue;}
            }
            if(m.probe){
                const int phase=canvasPushing?2:UltraDp::composing?1:0;
                for(int q=0;q<20;++q){
                    const uint8_t w=look(q&1?433920:868300);if(!w || phase!=(canvasPushing?2:UltraDp::composing?1:0))continue;
                    auto &l=m.level[phase][q&1];++l.n;l.sum+=w;if(w<=least89)++l.loud;if(w<l.top)l.top=w;
                }
                if(esp_timer_get_time()-rest>=500000){m.bus->endTransaction();vTaskDelay(1);m.bus->beginTransaction(cfg);rest=esp_timer_get_time();}
                continue;
            }
            const int i=m.plan.next();
            const bool panel=canvasPushing;
            const uint8_t v=look(m.plan.khz[i]);
            bool loud=m.floors[i].look(v);
            const bool sending=panel || canvasPushing;
            if(sending || UltraDp::composing || canvasBusy)noisy=esp_timer_get_time();
            if(loud && !clean(m.plan.khz[i]) && esp_timer_get_time()-noisy<15000 && v>(sending?panelRaw:calcRaw)){loud=false;m.guarded=m.guarded+1;}
            bool steady=false;
            if(loud || m.force){
                canvasQuietMs=millis();canvasQuiet=true;hushed=true;
                const int64_t t=esp_timer_get_time();while(canvasPushing && esp_timer_get_time()-t<10000){}   // one band, ~4 ms
            }
            const int known=loud && !m.force?recall(look,know,m.plan.khz[i],v):-1;
            if(known==-2){loud=false;m.falseHits=m.falseHits+1;}
            if(known>=0){                             // a remembered sender: recorded at once
                m.quick=true;m.hitFsk=know.v[known].fsk;m.width=0;m.centreUs=0;m.edge=0;
                if(!report(know.v[known].khz,v,i,known))break;
                rest=esp_timer_get_time();
                continue;
            }
            if(loud && !confirm(look,m.plan.khz[i],v,&steady)){loud=false;m.falseHits=m.falseHits+1;}
            if(loud || m.force){
                away=-1;turn=0;here=m.force?m.force:m.plan.khz[i];
                int i0=i;                             // the step that gets the hit
                if(!m.force){
                    Comb comb;
                    const int s=stronger(watch,m.plan,m.floors,i,v,&comb,steady?1:2);
                    if(s>=0){m.side=m.side+1;i0=s;}
                    else if(away<0 && comb.is(m.plan)){          // loud on several bands at once: interference, all its lines
                        m.combs=m.combs+1;m.cutKHz=m.plan.khz[i];m.cutRaw=v;m.falseHits=m.falseHits+1;
                        m.floors[i].reject(v);
                        for(int k=0;k<comb.n;++k)m.floors[comb.step[k]].reject(comb.raw[k]);
                        continue;
                    }
                }
                const int at=m.force?m.force:m.plan.khz[i0];
                const int64_t from=esp_timer_get_time();
                // The order of the measurements depends on the signal (UltraFinder::aim, 30.12.2026).
                if(away<0 && abs(at-m.cal)>=20000)calibrate(at);
                const Aim got=aim(watch,slim,at,m.force?0:wellKnown(at,choice),v);
                const Shape kind=got.kind;const uint8_t top=got.top;const int found=got.khz;
                if(away>=0){                          // heard meanwhile: that one first
                    m.aside=m.aside+1;m.quick=true;m.hitFsk=know.v[away].fsk;m.width=0;m.edge=0;m.centreUs=uint32_t(esp_timer_get_time()-from);
                    if(!report(know.v[away].khz,awayRaw,m.stepOf[away],away))break;
                    rest=esp_timer_get_time();
                    continue;
                }
                m.edge=got.edge;
                m.quick=got.quick;m.hitFsk=got.fsk && !m.force;
                m.width=kind==Unclear?0:kind==Wide?999:got.width;
                m.centreUs=uint32_t(esp_timer_get_time()-from);
                if(kind==Wide && !m.force){           // no sender: this one and its neighbours, only at this level
                    m.wides=m.wides+1;m.cutKHz=at;m.cutRaw=top;m.falseHits=m.falseHits+1;
                    for(int k=0;k<m.plan.size();++k)if(k==i0 || (abs(m.plan.khz[k]-at)<=500 && m.floors[k].fresh(v)))m.floors[k].reject(min(v,top));
                    continue;
                }
                if(m.force || top<=Floor::least){
                    if(!report(m.force?m.force:found,top,i0,-1))break;
                    rest=esp_timer_get_time();
                }else{m.floors[i0].reject(i0==i?v:top);m.falseHits=m.falseHits+1;}
            }
            const int64_t us=esp_timer_get_time();
            if(us-relaxed>=2000000){relaxed=us;for(int k=0;k<m.plan.size();++k)m.floors[k].relax();}
            const bool guest=serialBusySince;
            if(us-rest>=500000 || guest){             // idle task, and USB commands that need the SD card
                m.bus->endTransaction();
                vTaskDelay(1);
                for(int k=0;k<2000 && serialBusySince && !m.stop;++k)vTaskDelay(1);
                m.bus->beginTransaction(cfg);
                rest=esp_timer_get_time();
            }else if(m.writer && *m.writing && us-opened>=listenUs && eTaskGetState(m.writer)==eBlocked){
                m.bus->endTransaction();
                for(int k=0;k<windowTicks && *m.writing;++k)vTaskDelay(1);
                const int64_t t1=esp_timer_get_time();
                m.bus->beginTransaction(cfg);
                rest=opened=esp_timer_get_time();
                m.sdWait=max<uint32_t>(uint32_t(m.sdWait),uint32_t(rest-t1));
                const uint32_t gap=uint32_t(rest-us);
                m.sdMax=max<uint32_t>(uint32_t(m.sdMax),gap);m.sdSum=m.sdSum+gap;m.sdN=m.sdN+1;if(gap>50000)m.sdLong=m.sdLong+1;
            }
        }
        if(!m.hit)m.bus->endTransaction();
        canvasListen=false;canvasQuiet=false;
        m.done=true;vTaskDelete(nullptr);
    }
    int stepOf[Learned::most];                // step that hears a remembered sender, -1 = not chosen
    bool start(){
        int f[Learned::most];for(int k=0;k<know.n;++k)f[k]=know.v[k].khz;
        plan.favour(f,know.n);
        for(int k=0;k<Learned::most;++k){stepOf[k]=-1;if(k<know.n)for(int i=0;i<plan.size();++i)if(abs(plan.khz[i]-f[k])<=Learned::near && (stepOf[k]<0 || abs(plan.khz[i]-f[k])<abs(plan.khz[stepOf[k]]-f[k])))stepOf[k]=i;}
        learned=-1;
        bus=meterBus;cs=bruceConfigPins.LoRa_bus.cs;busy=getLoraBusyPin();
        if(!bus || cs<0 || busy<0 || !mem || !plan.grid)return false;
        stop=false;done=false;hit=false;
        if(xTaskCreatePinnedToCore(loop,"Finder",4096,this,4,&task,0)!=pdPASS){task=nullptr;done=true;return false;}
        return true;
    }
    void halt(){
        if(task && !done){stop=true;for(int i=0;i<3000 && !done;++i)delay(1);}
        task=nullptr;hit=false;
    }
    ~Scanner(){halt();if(done){free(mem);free(floors);}}
};
struct Heard {int khz=0,dbm=0;uint32_t times=1,mark=0,row=0;String name,path,clock;const char *what=nullptr;bool fresh=false;};   // fresh: came behind the watch face
static const char *const choicePath="/SubGHz/Finder.txt",*const knowPath="/SubGHz/Gemerkt.txt";
static bool choiceRead=false;
static int testProbe=0;         // USB "nav finder:probe<0-3>": draws all the time; 1 levels, 2 normal search, 3 invented hits
static int testTimes=1;                        // USB: that recording several times, each as another signal
static int testPeil=0,lastHit=0;               // USB "nav peil:<kHz>"; frequency of the last hit
static String testRaws;static int testKHz=0;   // USB: "nav finder:<kHz>[,<file.raws>]"
template<class T> static bool readList(T &to,const char *path){   // or the temporary file of an interrupted write
    for(int turn=0;turn<2;++turn){
        const String p=String(path)+(turn?"tmp":"");
        if(!SD.exists(p))continue;
        File f=SD.open(p,FILE_READ);
        char b[700]={};
        if(!f || f.isDirectory() || f.size()>=sizeof(b))continue;
        f.read(reinterpret_cast<uint8_t*>(b),f.size());f.close();
        if(to.load(b))return true;
    }
    return false;
}
static void loadChoice(){
    if(choiceRead || !setupSdCard())return;
    choiceRead=true;
    const bool ok=readList(choice,choicePath),mine=readList(know,knowPath);
    if(!mine)know.defaults();                 // no or damaged file: only the user's key
    Serial.printf("[Finder] choice file=%d own=%d remembered file=%d n=%d\n",int(ok),choice.n,int(mine),know.n);
}
template<class T> static void saveList(const T &from,const char *path){
    if(!setupSdCard() || !makeFolder("/SubGHz"))return;      // stays in RAM
    char b[700];const size_t n=from.save(b,sizeof(b));
    const String tmp=String(path)+"tmp";
    if(SD.exists(tmp))SD.remove(tmp);
    File f=SD.open(tmp,FILE_WRITE);
    const bool ok=f && f.write(reinterpret_cast<const uint8_t*>(b),n)==n;
    if(f)f.close();
    if(ok){if(SD.exists(path))SD.remove(path);SD.rename(tmp,path);}
}
static void saveChoice(){saveList(choice,choicePath);}
// The calibration is kept between hits of the same band; the search does not need it for 433,920 after each recording.
static bool toRadio(Scanner &c,SX1262 &radio,int khz,float bw,float shift=0){
    struct Bus{Bus(){ultraBusWanted=true;}~Bus(){ultraBusWanted=false;}} bus;      // FF17f: the writer waits before its next block
    const float f=khz/1000.0f+shift;const bool cal=abs(khz-c.cal)>=20000;
    int step=1,e=radio.standby();
    if(!e){step=2;e=radio.setRxBandwidth(bw);}
    if(!e && cal){step=3;e=radio.calibrateImage(f);}
    if(!e){step=4;e=radio.setFrequency(f,true);}
    if(!e){step=5;e=radio.startReceive();}
    if(e){Serial.printf("[Finder] radio error step=%d code=%d kHz=%d cal=%d\n",step,e,khz,c.cal);return false;}
    if(cal)c.cal=khz;
    return true;
}
// Records until 0.7 s of silence (ring = at most ~7 s). Nothing is drawn meanwhile.
static bool repeats(LiveRec::Live &l,UltraRec::Clean &c){   // is there a message in the recording?
    if(!l.cut.pulses || !c.learn(l.edges,l.cut.floorDbm()) || !c.message)return false;
    std::unique_ptr<Regular> r(new(std::nothrow) Regular);
    if(!r)return false;
    c.run(l.edges,[&](bool o,uint64_t us){r->add(o,uint32_t(min<uint64_t>(us,4000000)));});
    return r->ok();
}
// tone != nullptr: gives up at once (true) when the level stays up like a two-tone signal does.
// again: FSK found nothing here last time, it needs a longer steady level. side: unknown and weak = most likely
// interference: given up after 0.45 s without a message, and the remembered senders are heard meanwhile (sam.glanced).
// mine: a remembered sender, 0.4 s of silence are enough.
static bool record(LiveRec::Live &l,int khz,UltraRec::Clean &c,int hitRaw=0,bool *tone=nullptr,bool again=false,bool side=false,bool mine=false){
    bool checked=false;
    l.sam.glanced=-1;l.sam.glance=side && l.sam.glances;
    struct Off{LiveRec::Live &l;~Off(){l.sam.glance=false;}} off{l};
    if(!l.start())return false;
    l.begin(khz);
    const uint32_t t0=millis();
    uint32_t seen=0;Wait waiting;if(mine)waiting.still=Wait::brief;
    Steady steady(hitRaw,again);
    while(!ultraStopping() && !returnToMenu){
        l.pump([](uint8_t){});
        const uint32_t now=millis();
        if(tone && now-t0<400){
            const uint32_t head=l.sam.ring.head.load(std::memory_order_acquire);
            for(;seen!=head && !*tone;++seen){const uint16_t e=l.mem[seen&(LiveRec::ringPow2-1)];*tone=steady.add(uint8_t(e>>8),e&255);}
            if(*tone)break;
        }
        if(l.sam.glanced>=0)break;
        if(l.sam.glance && l.cut.pulses>=uint32_t(Wait::few))l.sam.glance=false;   // may be a message: no more holes
        if(waiting.over(now-t0,l.cut.pulses,l.cut.on) || now-t0>=6500 || l.cut.failed)break;
        if(!checked && now-t0>=(side?450u:1200u) && l.cut.pulses>=4){checked=true;if(!repeats(l,c))break;}
        if(now-t0>=2500 && l.cut.pulses<4)break;    // a carrier, FSK or LoRa
        delay(5);
    }
    l.end();
    ultraCore0Busy=true;                      // still our session
    return true;
}
// Second pass over the ring: now the noise is known from the first moment on.
static void again(LiveRec::Live &l,int floorL,int mean){
    const uint32_t head=l.sam.ring.head.load();
    if(head>LiveRec::ringPow2)return;         // the start is overwritten: keep the first pass
    l.edges.clear();l.cut=UltraRec::Slicer{};
    if(floorL>=0){l.cut.floorL=floorL;l.cut.weak.mean=mean;l.cut.floors[0]=uint8_t(floorL);l.cut.means[0]=uint16_t(mean);l.cut.blocks=1;}
    l.cut.tones.ring=l.fsk?&l.sam.ring:nullptr;l.cut.tones.read=0;
    l.cut.out=&l.edges;l.cut.begin(0);
    for(uint32_t i=0;i<head;++i)l.cut.push(l.mem[i]);
    l.cut.finish();l.cut.out=nullptr;
}
static bool loadRaws(LiveRec::Live &l,const String &path){   // USB test: a real recording instead of the radio
    File f=SD.open(path,FILE_READ);
    uint8_t h[20];
    if(!f || f.read(h,20)!=20 || memcmp(h,"LRAW",4))return false;
    if(!l.mem)l.mem=static_cast<uint16_t*>(heap_caps_malloc(size_t(LiveRec::ringPow2)*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!l.mem)return false;
    l.sam.ring.init(l.mem,LiveRec::ringPow2);
    const uint32_t n=min<uint32_t>((f.size()-20)/2,LiveRec::ringPow2);
    for(uint32_t i=0;i<n;){const size_t k=min<uint32_t>(16384,n-i);if(f.read(reinterpret_cast<uint8_t*>(l.mem+i),k*2)!=k*2)return false;i+=k;delay(1);}
    l.sam.ring.head.store(n);
    return true;
}
// FF15 (Go user 31.12.2026): writes one recording after the other while the search goes on. Core 1 below the tool task (2),
// so it never delays a hit by more than one sector. It touches only its own job; the tool task hands over and collects.
// Failure: no RAM for the task -> the tool task writes between two searches as in FF14; a card that hangs -> after 30 s
// the rest is given up and the memory of this job stays taken (it may still be in use).
struct Writer {
    enum {Idle,Busy,Ready};
    struct Job{LiveRec::Live *l=nullptr;uint32_t row=0,mark=0;String same;bool repeated=false,learnt=false;const char *err=nullptr;LiveRec::Saved out;} job;
    UltraRec::Clean clean;
    std::atomic<int> state{Idle};
    volatile bool writing=false,quit=false,done=true;
    TaskHandle_t task=nullptr;uint32_t since=0;
    void work(){
        // FF13: not for FSK. The first complete frame of the user's key is a short start packet, the same with every press:
        // 19 of 25 different recordings were dropped (30.12.2026 23:44).
        job.repeated=job.same.length() && SD.exists(job.same);
        if(job.repeated)return;
        job.err=LiveRec::save(*job.l,clean,job.out,false,folderKHz(job.l->khz));
        job.learnt=!job.err && clean.message && clean.pattern && job.mark;
    }
    static void loop(void *arg){
        Writer &w=*static_cast<Writer*>(arg);
        LiveRec::giveWayTask=xTaskGetCurrentTaskHandle();ultraBusYields=LiveRec::giveWayTask;
        // The first look at the free space after a start reads the whole table (~1.2 s): now, not at the first press.
        w.writing=true;if(sdcardMounted)SD.usedBytes();w.writing=false;
        while(!w.quit){
            if(w.state.load(std::memory_order_acquire)!=Busy){ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(200));continue;}
            w.writing=true;w.work();w.writing=false;
            w.state.store(Ready,std::memory_order_release);
        }
        LiveRec::giveWay=nullptr;LiveRec::giveWayTask=nullptr;ultraBusYields=nullptr;
        w.done=true;vTaskDelete(nullptr);
    }
    bool start(){
        done=false;
        if(xTaskCreatePinnedToCore(loop,"FinderSD",10240,this,1,&task,1)!=pdPASS){task=nullptr;done=true;Serial.println("[Finder] no writer task");}
        return task;
    }
    void go(){
        job.repeated=job.learnt=false;job.err=nullptr;job.out=LiveRec::Saved{};since=millis();
        if(task){state.store(Busy,std::memory_order_release);xTaskNotifyGive(task);}
        else {work();state.store(Ready,std::memory_order_release);}
    }
    bool end(){                               // false: the card hangs, this object must stay
        quit=true;if(task && !done)xTaskNotifyGive(task);
        for(int i=0;i<6000 && !done;++i)delay(5);
        return done;
    }
};
enum Next {Leave,Save,Open,Erase,Fail};
struct Session {
    Scanner scan;
    LiveRec::Live *live=nullptr;
    UltraRec::Clean clean;
    std::vector<Heard> heard;                 // newest first
    std::vector<int> tones;                   // frequencies to record as FSK at once
    Patience patience;bool message=false;     // message: the last recording held one or was unclear
    std::vector<int> plain;                   // FSK found nothing there: next time on/off for the whole press
    struct Spare{uint16_t *d=nullptr;uint32_t n=0;int khz=0;bool fsk=false;} spare[3];int spares=0;   // strong, but not kept
    int focus=-1,open=-1,hitDbm=0;
    // Good recordings wait in PSRAM (FF12, FF14) and the search goes on at once. FF15: the writer takes them one by one.
    struct Kept{LiveRec::Live *l;uint32_t row,mark;};
    std::vector<Kept> kept;uint32_t keptAt=0,rows=0;bool loose=false;     // loose: live itself is not saved yet (no RAM to park it)
    static constexpr size_t keptMost=40;
    Writer *writer=nullptr;bool dirty=false,jump=false;  // dirty: a row has changed since the last picture; jump: a new one
                                              // is shown at the top
    std::vector<Learned::One> learnt;bool fresh=false;   // added to know outside the search; fresh: a new sender is among them
    // FF17: what came since the watch face covers the list. The marks stay until the list is covered again.
    bool covered=false;unsigned news=0;
    void status() const {
        char t[16]="Sucht";
        if(news>99)strcpy(t,"99+ neu");else if(news)snprintf(t,sizeof(t),"%u neu",news);
        ultraToolNews(t);
    }
    void look(){
        const bool on=ultraOverlayActive();
        if(on==covered)return;
        covered=on;news=0;
        if(on)for(auto &h:heard)h.fresh=false;
        status();
    }
    bool waiting(uint32_t row) const {
        if(writer && writer->state!=Writer::Idle && writer->job.row==row)return true;
        for(auto &k:kept)if(k.row==row)return true;
        return false;
    }
    bool park(){
        if(kept.size()>=keptMost || heap_caps_get_free_size(MALLOC_CAP_SPIRAM)<1000000)return false;
        void *q=LiveRec::takeBlock(sizeof(LiveRec::Live));
        if(!q)return false;
        LiveRec::Live *k=new(q) LiveRec::Live;               // delete = free(), right for PSRAM, too
        k->cut=live->cut;k->cut.out=nullptr;k->cut.tones.ring=nullptr;
        k->overruns=live->overruns;k->khz=live->khz;k->date=live->date;k->clock=live->clock;k->fsk=live->fsk;k->why=live->why;
        auto &e=live->edges;auto &to=k->edges;               // the edges move, the big ring stays
        for(uint32_t i=0;i<e.blocks;++i)to.blk[i]=e.blk[i];
        to.n=e.n;to.blocks=e.blocks;to.full=e.full;e.n=e.blocks=0;e.full=false;
        // only as much RAM as needed (a block has 128 KB)
        if(to.blocks==1 && to.n)if(void *w=LiveRec::takeBlock(size_t(to.n)*4)){memcpy(w,to.blk[0],size_t(to.n)*4);free(to.blk[0]);to.blk[0]=static_cast<uint32_t*>(w);}
        kept.push_back({k,0,0});keptAt=millis();
        return true;
    }
    bool endless=false;                       // the last recording was still running after 6.5 s
    ~Session(){
        if(writer && writer->end())delete writer;
        else if(writer && writer->job.l==live)live=nullptr;
        delete live;for(auto &k:kept)delete k.l;for(auto &x:spare)free(x.d);}
};
static String mhz(int khz){return String(MHz(khz).text)+" MHz";}
static String chosen(){
    String s;
    auto add=[&](const String &t){if(s.length())s+=" \xC2\xB7 ";s+=t;};
    for(int i=0;i<fixedCount;++i)if(choice.fixed[i])add(fixedList[i].name);
    for(int i=0;i<choice.n;++i)if(choice.own[i].on)add(choice.own[i].lo==choice.own[i].hi?String(MHz(choice.own[i].lo).text):String(MHz(choice.own[i].lo).text)+"-"+MHz(choice.own[i].hi).text);
    return s;
}
static uint32_t note(Session &s,Heard h){      // returns the number of the row, it stays when rows are joined
    tm d{};
    if(recClock(d)){char b[8];snprintf(b,sizeof(b),"%02d:%02d",d.tm_hour,d.tm_min);h.clock=b;}
    for(size_t i=0;i<s.heard.size();++i){
        Heard &o=s.heard[i];
        if(abs(o.khz-h.khz)>30 || o.mark!=h.mark || (!h.what && !h.mark) || bool(o.what)!=bool(h.what))continue;
        h.times=o.times+1;h.row=o.row;h.fresh|=o.fresh;if(!h.path.length()){h.path=o.path;if(!h.name.length())h.name=o.name;}
        s.heard.erase(s.heard.begin()+i);break;
    }
    if(!h.row)h.row=++s.rows;
    s.heard.insert(s.heard.begin(),h);
    if(s.heard.size()>50)s.heard.pop_back();
    s.focus=-1;
    return h.row;
}
static int rowAt(const Session &s,uint32_t row){for(size_t i=0;i<s.heard.size();++i)if(s.heard[i].row==row)return int(i);return -1;}
static bool has(const std::vector<int> &v,int khz){for(int t:v)if(abs(t-khz)<=sameFsk)return true;return false;}
static bool drop(std::vector<int> &v,int khz){
    const size_t n=v.size();
    v.erase(std::remove_if(v.begin(),v.end(),[&](int t){return abs(t-khz)<=sameFsk;}),v.end());
    return v.size()!=n;
}
static void keep(std::vector<int> &v,int khz){if(!has(v,khz) && v.size()<32)v.push_back(khz);}
// true: worth a file. Otherwise the step becomes less sensitive.
static bool judge(Session &s,int khz){
    LiveRec::Live &l=*s.live;
    again(l,l.cut.floorL,l.cut.weak.mean);
    const bool some=l.cut.pulses && s.clean.learn(l.edges,l.cut.floorDbm());
    uint64_t on=0;uint32_t longest=0;
    for(uint32_t i=0;i<l.edges.n;++i){const uint32_t e=l.edges.at(i);if(UltraRec::isOn(e)){on+=UltraRec::usOf(e);longest=max(longest,UltraRec::usOf(e));}}
    const bool good=some && repeats(l,s.clean);
    s.message=(some && s.clean.message && s.clean.pattern) ||
        (s.scan.hitRaw<=strongRaw && (l.fsk || longest>=uint32_t(longPulse)));   // strong and unclear: not deaf at once
    Serial.printf("[Finder] judge kHz=%d pulses=%lu clean=%lu message=%d pattern=%d longest=%lu onMs=%lu fsk=%d good=%d\n",khz,
        (unsigned long)l.cut.pulses,(unsigned long)(some?s.clean.pulses:0),int(some && s.clean.message),int(some && s.clean.pattern),
        (unsigned long)longest,(unsigned long)(on/1000),int(l.fsk),int(good));
    // Only signals with a file reach the list (user 30.12.2026). FSK is tried in the same press (session) and at
    // the next one; if it brings nothing, the press after that is recorded as on/off again.
    if(good){if(l.fsk)keep(s.tones,khz);return true;}
    if(l.fsk){drop(s.tones,khz);keep(s.plain,khz);}
    else if(!drop(s.plain,khz) && longest>=uint32_t(longPulse))keep(s.tones,khz);
    return false;
}
// A strong hit without a message: its levels are kept in RAM (no time lost now) and written at the end of the search.
static void spareIt(Session &s,int khz){
    LiveRec::Live &l=*s.live;
    const uint32_t n=min<uint32_t>(l.sam.ring.head.load(),60000);
    if(s.scan.hitRaw>strongRaw || n<1000 || !l.mem)return;
    auto &x=s.spare[s.spares%3];
    if(!x.d)x.d=static_cast<uint16_t*>(LiveRec::takeBlock(60000*2));
    if(!x.d)return;
    memcpy(x.d,l.mem,n*2);x.n=n;x.khz=khz;x.fsk=l.fsk;++s.spares;
}
static void writeSpare(Session &s){
    if(!s.spares || !setupSdCard() || !makeFolder("/SubGHz") || !makeFolder("/SubGHz/Pruefen"))return;
    for(int i=0;i<3;++i){
        auto &x=s.spare[i];if(!x.n)continue;
        const String p="/SubGHz/Pruefen/verworfen"+String(i+1)+".raws";
        if(SD.exists(p))SD.remove(p);
        LiveRec::writeFile(p,[&](auto put){
            uint8_t h[20]={'L','R','A','W'};
            UltraOok::put16(h+4,1);UltraOok::put16(h+6,sizeof(h));UltraOok::put32(h+8,uint32_t(x.khz)*1000);UltraOok::put32(h+12,x.n);UltraOok::put32(h+16,x.fsk?1562:3736);
            return put(h,sizeof(h)) && put(x.d,size_t(x.n)*2);
        });
    }
}
static uint32_t markOf(Session &s,const UltraRec::Edges &e){
    Mark m;
    s.clean.run(e,[&](bool on,uint64_t us){m.add(on,uint32_t(min<uint64_t>(us,4000000)));});
    return m.get();
}
// The row appears at once, the file follows (user 31.12.2026). Right after judge(): clean still belongs to this recording.
static void announce(Session &s,const LiveRec::Live &l,uint32_t *row,uint32_t *mark,int other=0){
    Heard h;h.khz=l.khz;h.dbm=s.hitDbm;h.mark=markOf(s,l.edges);
    if(h.mark)h.mark+=uint32_t(other);
    s.look();h.fresh=s.covered;
    *mark=h.mark;*row=note(s,h);s.dirty=s.jump=true;
    if(s.covered){++s.news;s.status();}
    ultraHapticNews(1);
    Serial.printf("[Finder] news %u covered=%d row=%lu\n",s.news,int(s.covered),(unsigned long)*row);
}
// Takes the result of the writer and gives it the next recording, oldest first. Tool task, a few µs.
static void feed(Session &s){
    Writer &w=*s.writer;
    if(w.state.load(std::memory_order_acquire)==Writer::Ready){
        auto &j=w.job;const int at=rowAt(s,j.row);
        if(j.err){Serial.printf("[Finder] save: %s\n",j.err);if(at>=0 && !s.heard[at].path.length())s.heard[at].what=j.err;}
        else if(j.repeated)Serial.println("[Finder] same signal, no new file");
        else {
            if(at>=0 && s.covered && j.out.name.length() && s.heard[at].name!=j.out.name){   // recognised: only once per row
                ultraHapticNews(2);Serial.printf("[Finder] news name=%s row=%lu\n",j.out.name.c_str(),(unsigned long)j.row);
            }
            if(at>=0){s.heard[at].path=j.out.clean.length()?j.out.clean:j.out.original;s.heard[at].name=j.out.name;}
            if(j.learnt && s.learnt.size()<64){
                const int i=know.find(j.l->khz,15);
                if(i<0 || know.v[i].fsk!=j.l->fsk)s.fresh=true;
                s.learnt.push_back(Learned::One{j.l->khz,j.l->fsk,1,false});
            }
        }
        Serial.printf("[Finder] stored in %lu ms, %u left, stack %u\n",(unsigned long)(millis()-w.since),unsigned(s.kept.size()),w.task?unsigned(uxTaskGetStackHighWaterMark(w.task)):0u);
        if(j.l!=s.live)delete j.l;
        j.l=nullptr;s.dirty=true;w.state=Writer::Idle;
    }
    if(w.state==Writer::Idle && !s.kept.empty()){
        const auto k=s.kept.front();s.kept.erase(s.kept.begin());
        w.job.l=k.l;w.job.row=k.row;w.job.mark=k.mark;w.job.same="";
        const int at=rowAt(s,k.row);
        if(k.mark && !k.l->fsk && at>=0)w.job.same=s.heard[at].path;
        w.go();
    }
}
// Until everything is written. The radio is off here.
static void drain(Session &s){
    auto run=[&](){
        uint32_t t0=millis(),job=s.writer->since;   // 30 s for each one, counted from here: a recording may have held it up
        for(feed(s);s.writer->state!=Writer::Idle || !s.kept.empty();feed(s)){
            if(job!=s.writer->since){job=s.writer->since;t0=millis();}
            if(millis()-t0>30000){Serial.println("[Finder] SD card hangs, given up");return false;}
            delay(2);
        }
        return true;
    };
    if(!run() || !s.loose)return;
    s.loose=false;                            // the last one had no room to wait
    Writer &w=*s.writer;
    announce(s,*s.live,&w.job.row,&w.job.mark);
    const int at=rowAt(s,w.job.row);
    w.job.same=w.job.mark && !s.live->fsk && at>=0?s.heard[at].path:String();
    w.job.l=s.live;w.go();run();
}
// The scanner reads the remembered senders all the time: they only change while it is stopped.
static void learn(Session &s){
    bool save=false;
    for(auto &x:s.learnt){
        const bool n=know.add(x.khz,x.fsk);save|=n;
        if(n)Serial.printf("[Finder] remembered %d kHz fsk=%d new=1 n=%d\n",x.khz,int(x.fsk),know.n);
    }
    s.learnt.clear();s.fresh=false;
    if(save)saveList(know,knowPath);
}
static Next session(Module &mod,SX1262 &radio,Session &s){
    // The crystal stays on between two modes: 5 ms less per recording (RadioLib waits for it otherwise).
    struct Quick{SX1262 &r;bool was;~Quick(){r.standbyXOSC=was;}} quickly{radio,radio.standbyXOSC};
    radio.standbyXOSC=true;
    ConfigFSK_t cfg;
    cfg.frequency=433.92f;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;cfg.receiverBandwidth=scanBw;cfg.preambleLength=16;cfg.power=-9;
    if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return Fail;
    radio.setCRC(0);radio.setSyncWord(nullptr,0);  // levels only
    int band=433920;                              // calibrated for 868 MHz if that is searched
    for(int i=0;i<s.scan.plan.size();++i)if(s.scan.plan.khz[i]>=863000 && s.scan.plan.khz[i]<=870000)band=868300;
    s.scan.cal=0;
    if(!toRadio(s.scan,radio,band,scanBw))return Fail;
    delay(10);
    ultraCore0Claim();                        // stays claimed until the search is over (search())
    // FF17e: declared before «end»: back to normal only when the scanner is gone.
    struct Above{const UBaseType_t base=uxTaskPriorityGet(nullptr);void up(){vTaskPrioritySet(nullptr,5);}void down(){vTaskPrioritySet(nullptr,base);}~Above(){ultraBusWanted=false;down();}} above;
    s.scan.owner=xTaskGetCurrentTaskHandle();
    if(!s.scan.start())return Fail;
    struct End{Scanner &c;~End(){c.halt();}} end{s.scan};
    s.status();
    // FF17d: the writer inherits priority 4 on the bus and keeps it as long as it holds the file system. It starved this
    // task for up to 500 ms after a hit. So: take the hit and set the radio above it (FF17e: the scanner raises this task).
    LiveRec::giveWay=&s.scan.hit;
    struct Way{~Way(){LiveRec::giveWay=nullptr;}} way;
    auto rest=[&](int ms){for(int k=0;k<ms && !s.scan.hit;++k)delay(1);};   // a hit waits 1 ms
    uint32_t charged=millis()-10000;          // FF17e: the battery every 10 s, not 80 times a second (its lock takes up to 40 ms)
    uint32_t t0=millis(),n0=s.scan.looks;
    // One hit: record and judge. Nothing is drawn.
    enum Did {Nothing,Keep,Shown,Broken};     // Shown: the list has changed
    auto handle=[&]()->Did{
        s.look();
        if(testKHz && !testRaws.length()){s.scan.force=testKHz;testKHz=0;}
        if(millis()-t0>=10000){
            Serial.printf("[Finder] looks/s=%lu round=%lu us false=%lu fails=%lu comb=%lu wide=%lu last=%d/-%d fav=%d aside=%lu cal=%d n=%lu bad=%lu calUs=%lu\n",(unsigned long)((s.scan.looks-n0)*1000ULL/(millis()-t0)),
                (unsigned long)(uint64_t(s.scan.plan.round())*1000ULL*(millis()-t0)/max<uint32_t>(1,s.scan.looks-n0)),(unsigned long)s.scan.falseHits,(unsigned long)s.scan.fails,(unsigned long)s.scan.combs,(unsigned long)s.scan.wides,int(s.scan.cutKHz),int(s.scan.cutRaw)/2,s.scan.plan.favs,(unsigned long)s.scan.aside,s.scan.cal,(unsigned long)s.scan.cals,(unsigned long)s.scan.calBad,(unsigned long)s.scan.calUs);
            for(int g=0;g<know.n;++g){            // why is a remembered sender not heard?
                const int st=s.scan.stepOf[g];if(st<0)continue;const Floor &q=s.scan.floors[st];
                Serial.printf("[Finder] own %d floor=-%d mute=-%d failed=%d kept=%u\n",know.v[g].khz,q.f/32,q.mute/2,int(know.v[g].failed),unsigned(s.kept.size()));
            }
            Serial.printf("[Finder] gaps sd max=%lu us n=%lu sum=%lu ms over50=%lu wait=%lu us\n",(unsigned long)s.scan.sdMax,(unsigned long)s.scan.sdN,(unsigned long)(s.scan.sdSum/1000),(unsigned long)s.scan.sdLong,(unsigned long)s.scan.sdWait);
            Serial.printf("[Finder] picture calc=%lu us copy=%lu us panel=%lu us rows=%lu stops=%lu guarded=%lu hitwait max=%lu mean=%lu us n=%lu\n",(unsigned long)UltraDp::composeUs,(unsigned long)UltraDp::showUs,(unsigned long)canvasPushUs.load(),(unsigned long)canvasPushRows.load(),(unsigned long)UltraDp::drawStops,(unsigned long)s.scan.guarded,(unsigned long)s.scan.hitWait,(unsigned long)(s.scan.hitN?s.scan.hitSum/s.scan.hitN:0),(unsigned long)s.scan.hitN);
            if(s.scan.probe)for(int p=0;p<3;++p)for(int b=0;b<2;++b){const auto &l=s.scan.level[p][b];
                Serial.printf("[Finder] probe %s %d n=%lu loud=%lu mean=-%lu top=-%d\n",p==2?"panel":p?"calc":"quiet",b?433:868,(unsigned long)l.n,(unsigned long)l.loud,(unsigned long)(l.n?l.sum/l.n/2:0),l.top/2);}
            t0=millis();n0=s.scan.looks;
        }
        if(!s.scan.hit){
            const uint32_t still=millis()-s.keptAt;
            if(!s.writer->task)return s.kept.size() && still>=(s.kept.size()<=2?3000u:12000u)?Keep:Nothing;   // as FF14
            feed(s);
            if(s.fresh && still>=1500)return Keep;     // a new sender: the search starts again and knows it
            // «saved» can wait: a picture costs ~130 ms of listening, so one for all of them
            return s.dirty && still>=1500 && s.kept.empty() && s.writer->state==Writer::Idle?Shown:Nothing;
        }
        {const uint32_t w=uint32_t(esp_timer_get_time()-s.scan.hitAt);s.scan.hitWait=max<uint32_t>(uint32_t(s.scan.hitWait),w);s.scan.hitSum=s.scan.hitSum+w;s.scan.hitN=s.scan.hitN+1;
            if(w>10000)Serial.printf("[Finder] hit waited %lu us stage=%d state=%d\n",(unsigned long)w,s.scan.hitStage,s.scan.hitState);}
        above.up();
        int known=s.scan.learned;                 // a remembered sender: exactly its frequency and kind
        int khz=known>=0?know.v[known].khz:nice(s.scan.hitKHz,choice);
        s.hitDbm=-(int(s.scan.hitRaw)+1)/2;
        const uint32_t a=millis();
        LiveRec::Live &l=*s.live;
        auto tune=[&](bool fsk){
            l.fsk=fsk;if(known>=0)khz=know.v[known].khz;else if(fsk)khz=exact(s.scan.hitKHz);
            return toRadio(s.scan,radio,khz,fsk?LiveRec::fskBw:LiveRec::rxBw,fsk?LiveRec::fskAbove:0);
        };
        const bool tuned=tune(known>=0?know.v[known].fsk:has(s.tones,khz) || (s.scan.hitFsk && !has(s.plain,exact(s.scan.hitKHz))));
        above.down();
        if(!tuned)return Broken;
        Serial.printf("[Finder] hit measured=%d kHz=%d dBm=%d fsk=%d side=%lu looks=%lu false=%lu fails=%lu setupMs=%lu centreMs=%lu quick=%d width=%d comb=%lu wide=%lu known=%d edge=%d aside=%lu\n",int(s.scan.hitKHz),khz,s.hitDbm,
            int(l.fsk),(unsigned long)s.scan.side,(unsigned long)s.scan.looks,(unsigned long)s.scan.falseHits,(unsigned long)s.scan.fails,(unsigned long)(millis()-a),(unsigned long)(s.scan.centreUs/1000),int(s.scan.quick),int(s.scan.width),(unsigned long)s.scan.combs,(unsigned long)s.scan.wides,known,int(s.scan.edge),(unsigned long)s.scan.aside);lastHit=khz;
        const uint32_t from=millis();
        bool tone=false;
        // unknown and weak: the recorder looks at the remembered senders in between
        const bool side=known<0 && s.scan.hitRaw>strongRaw;
        int who[Learned::most];l.sam.glances=0;
        if(side)for(int g=0;g<know.n && l.sam.glances<LiveRec::Sampler::glanceMost;++g){
            const int st=s.scan.stepOf[g];if(st<0 || abs(know.v[g].khz-khz)<=Learned::wide)continue;
            const Floor &q=s.scan.floors[st];int lim=min<int>(least89,q.f/16-Floor::above);if(q.mute)lim=min<int>(lim,q.mute-18);
            if(lim<20)continue;
            who[l.sam.glances]=g;l.sam.glanceLim[l.sam.glances]=uint8_t(lim);l.sam.glanceFrf[l.sam.glances++]=LiveRec::Sampler::frfOf(uint32_t(know.v[g].khz)*1000);
        }
        l.sam.backFrf=LiveRec::Sampler::frfOf(uint32_t(khz)*1000+(l.fsk?uint32_t(LiveRec::fskAbove*1e6f):0));
        if(!record(l,khz,s.clean,s.scan.hitRaw,l.fsk?nullptr:&tone,known<0 && has(s.plain,khz),side,known>=0))return Broken;
        auto other=[&]()->bool{               // heard meanwhile: that one, at once
            known=who[l.sam.glanced];l.sam.glances=0;tone=false;
            s.scan.hitRaw=l.sam.glanceLim[l.sam.glanced];s.scan.hitStep=s.scan.stepOf[known];s.scan.aside=s.scan.aside+1;
            if(!tune(know.v[known].fsk))return false;
            Serial.printf("[Finder] aside after %lu ms: %d kHz\n",(unsigned long)(millis()-from),khz);
            return record(l,khz,s.clean,s.scan.hitRaw,l.fsk?nullptr:&tone,false,false,true);
        };
        if(l.sam.glanced>=0 && !other())return Broken;
        if(tone){                             // two tones: again as FSK, still during this press
            if(!tune(true))return Broken;
            Serial.printf("[Finder] steady level after %lu ms: FSK at %d kHz\n",(unsigned long)(millis()-from),khz);
            // FF12: weak and unknown stays weak and unknown. Without this the short limits were lost here: 870 MHz, 1.7 s.
            l.sam.backFrf=LiveRec::Sampler::frfOf(uint32_t(khz)*1000+uint32_t(LiveRec::fskAbove*1e6f));
            const bool weak=side && known<0;
            const int one=know.find(khz,15);  // measured, but it is a remembered one: quick presses stay apart
            if(!record(l,khz,s.clean,s.scan.hitRaw,nullptr,false,weak,known>=0 || (one>=0 && know.v[one].fsk)))return Broken;
            if(weak && l.sam.glanced>=0 && !other())return Broken;
        }
        s.endless=millis()-from>=6500;
        const bool good=judge(s,khz);
        // Nothing came although something was there: the next hit is measured. Mere noise says nothing about the sender.
        if(known>=0)know.v[known].failed=!good && (s.scan.hitRaw<=strongRaw || l.cut.pulses>=uint32_t(Wait::few));
        else for(int g=0;g<know.n;++g)know.v[g].failed=false;
        if(!good)spareIt(s,khz);
        if(good){
            // Never ends: one file is enough, the step hears it again when it gets louder or after about a minute.
            if(s.endless)s.scan.floors[s.scan.hitStep].reject(uint8_t(s.scan.hitRaw));
            if(!s.park()){s.loose=true;return Keep;}
            Serial.printf("[Finder] kept %u, search goes on after %lu ms, ram %u psram %u\n",unsigned(s.kept.size()),(unsigned long)(millis()-a),unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
            if(!toRadio(s.scan,radio,s.scan.cal,scanBw))return Broken;
            delay(2);
            s.scan.hit=false;
            announce(s,*s.kept.back().l,&s.kept.back().row,&s.kept.back().mark);
            return Shown;
        }
        if(!has(s.tones,khz) && !((s.message || known>=0) && s.patience.forgive(khz,millis())))s.scan.floors[s.scan.hitStep].reject(uint8_t(s.scan.hitRaw));
        if(!toRadio(s.scan,radio,s.scan.cal,scanBw))return Broken;
        delay(2);
        s.scan.hit=false;                     // goes on
        return Nothing;
    };
    while(!ultraStopping() && !returnToMenu){
        if(!s.scan.hit && millis()-charged>=10000){charged=millis();if(lowBattery())return Leave;}
        Did did=Nothing;
        if(ultraOverlayBusy() || testRaws.length()){   // the watch face lies over the tool: the search goes on
            if(testRaws.length())return Leave;
            did=handle();
            if(did==Keep)return Save;
            if(did==Broken)return Fail;
            rest(10);
            continue;
        }
        std::vector<UltraDp::Row> rows={{UltraDp::iRadio,"H\xC3\xB6rt zu",chosen(),0,99}};
        for(auto &h:s.heard){
            const String times=h.times>1?" \xC2\xB7 "+String((unsigned long)h.times)+"x":String();
            rows.push_back({h.what?UltraDp::iMeter:UltraDp::iWave,mhz(h.khz)+times+"  "+String(h.dbm)+" dBm",
                (h.clock.length()?h.clock+"  ":String())+String(h.what?h.what:h.name.length()?h.name.c_str():!h.path.length() && s.waiting(h.row)?"wartet":"Unbekannt"),0,h.path.length()?0:99,h.row,h.fresh});
        }
        s.dirty=false;s.scan.probe=testProbe==1;s.scan.stress=testProbe==3;if(testProbe)canvasPanelChanged();   // whole picture = worst case
        const uint32_t drawn=millis();
        UltraDp::chooseTick=[&](){
            if(testProbe && millis()-drawn>=(testProbe==1?600u:260u))return true;     // USB: draws all the time
            if(ultraOverlayBusy() || testRaws.length())return true;
            rest(6);
            did=handle();
            return did!=Nothing;
        };
        UltraOv::stopTask=xTaskGetCurrentTaskHandle();UltraOv::waitDraw=&canvasQuiet;UltraOv::stopDraw=&s.scan.hit;
        const int a=UltraDp::listScreen(String(unsigned(s.heard.size()))+" Treffer","Suche läuft",rows,s.focus);
        UltraOv::stopDraw=nullptr;UltraOv::waitDraw=nullptr;UltraDp::chooseTick=nullptr;
        if(did==Keep)return Save;
        if(did==Broken)return Fail;
        if(a==UltraDp::kListRefresh){if(s.jump)UltraDp::listKeepTop=0;s.jump=false;continue;}
        if(a<0){Serial.printf("[Finder] left: %d stopping=%d menu=%d\n",a,int(ultraStopping()),int(returnToMenu));return Leave;}
        if(a>0 && UltraDp::heldMs>=600){s.focus=a;s.open=a-1;return Erase;}      // hold = delete, as in the lists
        if(a>0 && (s.heard[a-1].path.length() || s.waiting(s.heard[a-1].row))){s.focus=a;s.open=a-1;return Open;}
    }
    return Leave;
}
// After the file window or a deletion: a row whose file is gone leaves the list («Datei fehlt», user 30.12.2026).
// Renamed or moved away, but the original is still there: the row opens that one.
static void tidy(Session &s,size_t i){
    if(i>=s.heard.size() || !setupSdCard())return;
    Heard &h=s.heard[i];
    if(h.path.length() && SD.exists(h.path))return;
    const String other=h.path.endsWith("_ohne.sub")?h.path.substring(0,h.path.length()-9)+".sub":String();
    if(other.length() && SD.exists(other)){h.path=other;return;}
    s.heard.erase(s.heard.begin()+i);s.focus=-1;
}
static void search(){
    Session *s=new(std::nothrow) Session;
    if(!s)return;
    struct Free{Session *s;~Free(){delete s;ultraRestOff=false;ultraCore0Busy=false;}} release{s};
    s->live=new(std::nothrow) LiveRec::Live;
    if(!s->live || !s->scan.alloc()){displayError("Speicher knapp",true);return;}
    s->live->keep=true;
    s->scan.plan.make(choice,s->scan.mem);
    for(int i=0;i<Plan::maxGrid;++i)s->scan.floors[i]=Floor{};
    s->writer=new(std::nothrow) Writer;
    if(!s->writer){displayError("Speicher knapp",true);return;}
    if(s->writer->start()){s->scan.writing=&s->writer->writing;s->scan.writer=s->writer->task;}
    UltraMC::RadioHold hold;                  // MeshCore waits for the whole search, also while a file is saved
    UltraViewing viewing;
    ultraRestOff=true;
    // One tool from start to end: with a new frame per file the watch face over the search ended it.
    struct Tool{bool is=false;void on(){if(!is){ultraFramePush(true,"Finder");is=true;}}void off(){if(is){ultraFramePop();is=false;}}~Tool(){off();}} tool;
    tool.on();
    Serial.printf("[Finder] start steps=%d extra=%d\n",s->scan.plan.grid,s->scan.plan.extra);
    while(!ultraStopping() && !returnToMenu){
        if(testKHz && testRaws.length()){
            const int k=testKHz;testKHz=0;
            s->live->fsk=false;s->live->khz=k;s->live->clock=recClock(s->live->date);s->hitDbm=-50;
            const bool ok=loadRaws(*s->live,testRaws);testRaws="";
            for(int i=0;ok && i<testTimes;++i){
                s->live->cut=UltraRec::Slicer{};again(*s->live,-1,0);
                if(!judge(*s,k))break;
                if(!s->park()){s->loose=true;drain(*s);continue;}
                announce(*s,*s->kept.back().l,&s->kept.back().row,&s->kept.back().mark,i);
            }
            Serial.printf("[Finder] test raws=%d heard=%u\n",int(ok),unsigned(s->heard.size()));
        }
        Next next=Fail;
        withRadio([&](Module &mod,SX1262 &radio)->const char*{next=session(mod,radio,*s);return next==Fail?"Funkfehler":nullptr;});
        const uint32_t row=(next==Open || next==Erase)?s->heard[s->open].row:0;
        if(row || s->loose || !s->writer->task)drain(*s);
        learn(*s);
        if(row){                              // new rows move the chosen one
            s->open=rowAt(*s,row);
            if(s->open<0)continue;
        }
        if(next==Save)continue;
        else if(next==Open || next==Erase){
            const String path=s->heard[s->open].path;
            if(next==Erase){
                if(!path.length())s->heard.erase(s->heard.begin()+s->open);     // «SD fehlt»: only a line
                else if(setupSdCard() && (!SD.exists(path) || UltraDp::deleteFile(SD,path)))tidy(*s,s->open);
            }else if(!path.length())continue;     // waited, then the card failed: the row says why
            else if(setupSdCard() && !SD.exists(path))tidy(*s,s->open);
            else {tool.off();ultraRestOff=false;ultraCore0Busy=false;UltraDp::fileWindow(SD,path,false);ultraRestOff=true;tool.on();tidy(*s,s->open);}
        }
        else if(testKHz && testRaws.length())continue;
        else break;
    }
    drain(*s);learn(*s);
    writeSpare(*s);
}
// ---- Peilmodus (Go user 30.12.2026) ----
// One frequency is held, the poller of the Signalmesser reads the level every ms, UltraFinder::Track judges it.
// Louder = nearer: text and vibration (the faster the nearer). Picture: existing D+ rows until the design exists.
// Failure: radio, RAM or poller missing -> text; signal gone -> «Kein Signal», nothing vibrates.
constexpr float peilBw=117.3f;                // 6 dB more sensitive than the search, +-58 kHz
static const char *track(Module &mod,SX1262 &radio,int khz){
    ConfigFSK_t cfg;
    cfg.frequency=khz/1000.0f;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;cfg.receiverBandwidth=peilBw;cfg.preambleLength=16;cfg.power=-9;
    if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return "Funkfehler";
    radio.setCRC(0);radio.setSyncWord(nullptr,0);
    if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Funkfehler";
    delay(10);
    std::unique_ptr<Track> t(new(std::nothrow) Track);
    Poller poll;
    if(!t || !poll.start(mod))return "Speicher knapp";
    poll.enabled=true;
    ultraToolStatus("Peilt");
    uint32_t ticked=millis(),drawn=0,said=ticked;
    int shownLevel=-1,shownTrend=9,shownBest=-1;
    while(!ultraStopping() && !returnToMenu){
        if(lowBattery())return nullptr;
        if(poll.fails>200)return "Funkfehler";
        const int raw=t->level(),trend=t->trend(),best=t->best;
        shownLevel=raw;shownTrend=trend;shownBest=best;
        auto dbm=[](int r){return "-"+String((r+1)/2)+" dBm";};
        std::vector<UltraDp::Row> rows={
            {UltraDp::iMeter,raw?dbm(raw):String("Kein Signal"),!raw?"Sender dr\xC3\xBC" "cken oder n\xC3\xA4her gehen":trend>0?"N\xC3\xA4her":trend<0?"Weiter weg":"Gleich",0,99},
            {UltraDp::iStar,best<255?"Bestwert "+dbm(best):String("Noch kein Bestwert"),!raw || best==255?String():raw-best<4?String("Hier am st\xC3\xA4rksten"):String((raw-best+1)/2)+" dB schw\xC3\xA4" "cher als dort",0,99},
            {UltraDp::iRestart,"Neu beginnen","Bestwert l\xC3\xB6schen",0,99}};
        UltraDp::chooseTick=[&](){
            Poller::Sample s;
            while(poll.get(s))t->add(s.ms,s.raw);
            const uint32_t now=millis();
            const int beat=ultraOverlayBusy()?0:t->beat();
            if(beat && now-ticked>=uint32_t(beat)){ticked=now;ultraHapticTick();}
            if(now-said>=1000){said=now;Serial.printf("[Peil] kHz=%d dBm=%d trend=%d best=%d beat=%d fails=%lu\n",khz,-(t->level()/2),t->trend(),-(t->best/2),beat,(unsigned long)poll.fails);}
            if(testPeil || poll.fails>200)return true;
            if(ultraOverlayBusy() || now-drawn<1000)return false;
            if(abs(t->level()-shownLevel)<2 && t->trend()==shownTrend && abs(int(t->best)-shownBest)<2)return false;
            drawn=now;return true;
        };
        const int a=UltraDp::listScreen(mhz(khz),"Peilen",rows,-1);
        UltraDp::chooseTick=nullptr;
        if(testPeil)return nullptr;
        if(a==UltraDp::kListRefresh)continue;
        if(a<0)return nullptr;
        if(a==2)t->reset();
    }
    return nullptr;
}
static void peil(int khz){
    UltraMC::RadioHold hold;UltraViewing viewing;
    ultraRestOff=true;
    struct Free{~Free(){ultraRestOff=false;ultraFramePop();}} release;
    ultraFramePush(true,"Peilen");
    const char *e=nullptr;
    withRadio([&](Module &mod,SX1262 &radio)->const char*{e=track(mod,radio,khz);return e;});
    Serial.printf("[Peil] end %s\n",e?e:"ok");
}
// ---- choice ----
// Digits as in the frequency panel of the Signalmesser: 323 = 323,000 MHz. 0 = back.
static int askKHz(const char *what,int start){
    Keypad edit{start};
    bool bad=false;
    const char *keys[]={"1","2","3","4","5","6","7","8","9","<","0","OK"};
    while(!ultraStopping() && !returnToMenu){
        const bool wide=UltraDp::wide();
        const int cols=wide?6:3,gap=8,bh=wide?96:74,bw=(UltraDp::sw()-48-gap*(cols-1))/cols,top=wide?96:84;
        auto cell=[&](int i){return UltraOv::Box{24+i%cols*(bw+gap),top+i/cols*(bh+gap),bw,bh};};
        char label[24];edit.label(label,sizeof(label));
        const int a=UltraDp::choose(what,[&](int pressed){
            UltraDp::head(bad?String("Nur 150 - 960 MHz"):String(what),wide?String(bad?"Nur 150-960: ":"")+label:String(label));
            for(int i=0;i<12;++i){
                const auto b=cell(i);
                UltraDp::box(b,pressed==i || i==11?UltraDp::pal().active:UltraDp::pal().surface,16);
                if(pressed==i)UltraDp::outline(b,UltraDp::pal().accent,16);
                UltraDp::centred(keys[i],b.x+b.w/2,b.y+b.h/2,UltraDp::F_TILE,UltraDp::pal().text,b.w-8);
            }
            UltraDp::footItem(UltraDp::footBox(0,1),UltraDp::iBack,"Zur\xC3\xBC" "ck",pressed==100);
        },[&](){
            std::vector<UltraDp::Hit> h;
            for(int i=0;i<12;++i)h.push_back({cell(i),i,keys[i]});
            h.push_back({UltraDp::footBox(0,1),100,"Zur\xC3\xBC" "ck"});
            return h;
        });
        if(a==100 || a==UltraDp::Back || a==UltraDp::Quit)return 0;
        if(a>=0)bad=false;
        if(a>=0 && a<9)edit.digit(a+1);
        else if(a==10)edit.digit(0);
        else if(a==9){if(edit.n){--edit.n;edit.digits/=10;}}
        else if(a==11){if(inBand(edit.current()))return edit.current();bad=true;}
    }
    return 0;
}
static void open(){
    loadChoice();
    int focus=0;
    while(!returnToMenu && !ultraStopping()){
        using namespace UltraDp;
        const bool any=choice.any();
        std::vector<Row> rows={{iPlay,"Suchen",any?chosen():String("Nichts angekreuzt"),0}};
        auto tick=[&](bool on,const String &t,const String &sub){rows.push_back({on?iCheck:iNone,t,sub,0,99});};
        const int order[]={0,1,2,3,known,all};
        int selected=0;
        for(int i:order){
            if(choice.fixed[i])selected+=2;
            tick(choice.fixed[i],String(fixedList[i].name)+(i<known?" MHz":""),
                i==known?String(unsigned(sizeof(knownList)/sizeof(*knownList)))+" bekannte Frequenzen":String(fixedList[i].lo/1000)+" - "+String(fixedList[i].hi/1000)+" MHz");
        }
        for(int i=0;i<choice.n;++i)if(choice.own[i].on)selected+=choice.own[i].lo==choice.own[i].hi?1:2;
        for(int i=0;i<choice.n;++i){const Range &r=choice.own[i];
            tick(r.on,r.lo==r.hi?mhz(r.lo):String(MHz(r.lo).text)+" - "+MHz(r.hi).text,"Eigene \xC2\xB7 halten = l\xC3\xB6schen");}
        const int own=1+fixedCount,more=own+choice.n;
        rows.push_back({iEdit,"Eigene Frequenz","z. B. 323 oder 323,150",0});
        rows.push_back({iEdit,"Eigener Bereich","z. B. 315 bis 350",0});
        rows.push_back({iMeter,"Peilen","St\xC3\xA4rker = n\xC3\xA4her",0});
        if(testKHz && any)focus=0;
        if(testPeil){const int k=testPeil;testPeil=0;focus=more+2;peil(k);continue;}
        chooseTick=[](){return testKHz!=0 || testPeil!=0;};
        const int a=testKHz && any?0:listScreen(selected>1?"Anfang fehlt evtl.":"Sub-GHz","Frequenzfinder",rows,focus);
        chooseTick=nullptr;
        if(a==kListRefresh)continue;
        if(a<0)return;
        focus=a;
        if(a==0){if(any)search();continue;}
        if(a==more+2){const int k=askKHz("Peilen",lastHit?lastHit:433920);if(k)peil(k);continue;}
        if(a<own){
            bool &on=choice.fixed[order[a-1]];
            if(!on && order[a-1]==all && panel("Frequenzfinder","Alles",iInfo,"150 - 960 MHz","Eine Runde dauert etwa 0,4 s.\nTaste l\xC3\xA4nger halten.\nKurze Signale k\xC3\xB6nnen fehlen.","Einschalten",iCheck,false)!=1)continue;
            on=!on;
        }else if(a<more){
            const int i=a-own;
            if(heldMs>=600){
                if(panel("Frequenzfinder",rows[a].title,iDel,"Eintrag l\xC3\xB6schen?","Aufnahmen bleiben erhalten.","L\xC3\xB6schen",iDel,true)!=1)continue;
                choice.remove(i);
            }else choice.own[i].on=!choice.own[i].on;
        }else{
            if(choice.n>=ownMax){displayError("Liste voll (12)",true);continue;}
            const int lo=askKHz(a==more?"Eigene Frequenz":"Bereich von",a==more?433920:315000);
            if(!lo)continue;
            const int hi=a==more?lo:askKHz("Bereich bis",lo);
            if(!hi)continue;
            const int i=choice.add(lo,hi);
            if(i<0){displayError(i==-2?"Liste voll (12)":"150 - 960 MHz",true);continue;}
            focus=own+i;
        }
        saveChoice();
    }
}
} // namespace Finder
} // namespace UltraMeter
void ultraPeilUsb(const String &s){
    UltraMeter::Finder::testPeil=UltraMeter::inBand(s.toInt())?s.toInt():0;
    Serial.printf("[Peil] test kHz=%d\n",UltraMeter::Finder::testPeil);
}
void ultraFinderUsb(const String &s){
    using namespace UltraMeter::Finder;
    if(s=="gemerkt" || s.startsWith("vergiss:")){             // list / forget "vergiss:<kHz>", only while nothing is searched
        loadChoice();
        if(s[0]=='v' && !ultraCore0Busy){const int i=know.find(s.substring(8).toInt(),15);if(i>=0){for(int k=i;k+1<know.n;++k)know.v[k]=know.v[k+1];--know.n;saveList(know,knowPath);}}
        for(int i=0;i<know.n;++i)Serial.printf("[Finder] remembered %d kHz fsk=%d hits=%d\n",know.v[i].khz,int(know.v[i].fsk),know.v[i].hits);
        return;
    }
    if(s.startsWith("brumm")){ultraHapticNews(s.substring(5).toInt());Serial.println("[Finder] brumm");return;}   // does the motor disturb?
    if(s.startsWith("probe")){testProbe=constrain(int(s.substring(5).toInt()),0,3);Serial.printf("[Finder] probe=%d\n",int(testProbe));return;}
    const int c=s.indexOf(',');
    const int d=c<0?-1:s.indexOf(',',c+1);        // third part: how often
    UltraMeter::Finder::testTimes=d<0?1:constrain(int(s.substring(d+1).toInt()),1,30);
    UltraMeter::Finder::testRaws=c<0?String():d<0?s.substring(c+1):s.substring(c+1,d);
    UltraMeter::Finder::testKHz=UltraMeter::inBand(s.toInt())?s.toInt():0;
    Serial.printf("[Finder] test kHz=%d\n",UltraMeter::Finder::testKHz);
}
