// FB6 (Go user 1.1.2027): learn a key from the original remote. Receive only. Included after ultra_finder.inc.
// The scanner, recorder and judge of the Frequenzfinder, without its list and its writer: the first key searches
// (433, 868 and what is ticked in the finder), the next ones stay on that frequency, after 10 s everywhere again.
// Failure: no RAM / radio error -> listen() returns lost, MeshCore gets the chip back (withRadio); SD -> text from store().
#include "ultra_learn.h"
namespace UltraMeter {
namespace Finder {
static String learnRaws;static volatile int learnRawsKHz=0;   // USB test: a real recording instead of the radio
struct Learner {
    enum Event {None,Weak,Unclear,Everywhere,Pause,Good,Broken};
    static constexpr int lost=-100,weakDbm=-80;
    static constexpr uint32_t lockedMs=10000,pauseMs=180000;
    Session s;
    SX1262 *radio=nullptr;
    int lock=0,khz=0;uint32_t from=0,since=0;
    UBaseType_t base=1;
    bool weakOnce=false;Event event=None;
    bool prepare(){
        loadChoice();
        s.live=new(std::nothrow) LiveRec::Live;
        if(!s.live || !s.scan.alloc())return false;
        s.live->keep=true;
        return true;
    }
    void halt(){s.scan.halt();ultraBusWanted=false;vTaskPrioritySet(nullptr,base);}
    bool begin(){
        Choice c=choice;
        if(lock){c=Choice{};for(bool &f:c.fixed)f=false;c.add(lock,lock);}
        else c.fixed[0]=c.fixed[1]=true;
        s.scan.plan.make(c,s.scan.mem);
        for(int i=0;i<Plan::maxGrid;++i)s.scan.floors[i]=Floor{};
        s.scan.cal=0;
        const int band=lock?lock:868300;          // as in the finder: calibrated for 868 MHz if that is searched
        if(!toRadio(s.scan,*radio,band,scanBw))return false;
        delay(10);since=millis();
        return s.scan.start();
    }
    Event fail(){vTaskPrioritySet(nullptr,base);return event=Broken;}
    // One hit: record and judge, nothing is drawn. Shorter than handle() of the finder, same rules.
    Event take(){
        const int known=s.scan.learned;
        khz=known>=0?know.v[known].khz:nice(s.scan.hitKHz,choice);
        s.hitDbm=-(int(s.scan.hitRaw)+1)/2;
        LiveRec::Live &l=*s.live;
        auto tune=[&](bool fsk){
            l.fsk=fsk;if(known<0 && fsk)khz=exact(s.scan.hitKHz);
            return toRadio(s.scan,*radio,khz,fsk?LiveRec::fskBw:LiveRec::rxBw,fsk?LiveRec::fskAbove:0);
        };
        vTaskPrioritySet(nullptr,5);
        const bool tuned=tune(known>=0?know.v[known].fsk:has(s.tones,khz) || (s.scan.hitFsk && !has(s.plain,exact(s.scan.hitKHz))));
        vTaskPrioritySet(nullptr,base);
        if(!tuned)return fail();
        bool tone=false;l.sam.glances=0;
        const bool side=known<0 && s.scan.hitRaw>strongRaw;
        if(!record(l,khz,s.clean,s.scan.hitRaw,l.fsk?nullptr:&tone,known<0 && has(s.plain,khz),side,known>=0))return fail();
        if(tone && (!tune(true) || !record(l,khz,s.clean,s.scan.hitRaw,nullptr,false,side,known>=0)))return fail();
        const bool good=judge(s,khz);
        const bool weak=good && s.hitDbm<weakDbm && !weakOnce;
        Serial.printf("[Learn] kHz=%d dBm=%d fsk=%d pulses=%lu good=%d weak=%d locked=%d\n",khz,s.hitDbm,int(l.fsk),
            (unsigned long)l.cut.pulses,int(good),int(weak),int(lock!=0));
        if(known>=0)know.v[known].failed=!good;
        else for(int g=0;g<know.n;++g)know.v[g].failed=false;
        if(good && !weak)return event=Good;
        if(weak)weakOnce=true;
        else if(!has(s.tones,khz) && !((s.message || known>=0) && s.patience.forgive(khz,millis())))
            s.scan.floors[s.scan.hitStep].reject(uint8_t(s.scan.hitRaw));
        if(!toRadio(s.scan,*radio,s.scan.cal,scanBw))return fail();
        delay(2);
        s.scan.hit=false;                         // goes on
        // Interference comes and goes: only something that looked like a key press changes the text.
        return weak?Weak:s.hitDbm>=weakDbm && l.cut.pulses>=uint32_t(Wait::few)?Unclear:None;
    }
    Event tick(){
        if(event!=None)return event;
        if(learnRaws.length()){                   // USB test
            const String path=learnRaws;learnRaws="";halt();
            LiveRec::Live &l=*s.live;
            l.fsk=false;l.khz=khz=learnRawsKHz;s.hitDbm=-50;s.scan.hitRaw=100;
            const bool ok=setupSdCard() && loadRaws(l,path);
            if(ok){l.cut=UltraRec::Slicer{};again(l,-1,0);}
            const bool good=ok && judge(s,khz);
            Serial.printf("[Learn] raws=%d good=%d\n",int(ok),int(good));
            if(good)return event=Good;
            return begin()?Unclear:fail();
        }
        for(int k=0;k<6 && !s.scan.hit;++k)delay(1);
        if(s.scan.hit)return take();
        const uint32_t now=millis();
        if(now-from>=pauseMs)return event=Pause;
        if(!lock || now-since<lockedMs)return None;
        halt();lock=0;
        return begin()?Everywhere:fail();
    }
    // Radio on, view() again and again until a key is pressed on the screen or a signal is there.
    int listen(int fixed,const std::function<int()> &view){
        int a=lost;lock=fixed;event=None;
        withRadio([&](Module &,SX1262 &r)->const char*{
            radio=&r;base=uxTaskPriorityGet(nullptr);s.scan.owner=xTaskGetCurrentTaskHandle();
            struct Crystal{SX1262 &r;bool was;~Crystal(){r.standbyXOSC=was;}} crystal{r,r.standbyXOSC};
            r.standbyXOSC=true;
            ConfigFSK_t cfg;
            cfg.frequency=433.92f;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;cfg.receiverBandwidth=scanBw;cfg.preambleLength=16;cfg.power=-9;
            if(r.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return "Funkfehler";
            r.setCRC(0);r.setSyncWord(nullptr,0);   // levels only
            UltraViewing viewing;
            ultraCore0Claim();ultraRestOff=true;
            struct End{Learner &l;~End(){l.halt();UltraOv::stopDraw=nullptr;UltraOv::waitDraw=nullptr;ultraRestOff=false;ultraCore0Busy=false;l.radio=nullptr;}} end{*this};
            if(!begin())return "Funkfehler";
            from=millis();
            while(!ultraStopping() && !returnToMenu){
                UltraOv::stopTask=xTaskGetCurrentTaskHandle();UltraOv::waitDraw=&canvasQuiet;UltraOv::stopDraw=&s.scan.hit;
                a=view();
                UltraOv::stopDraw=nullptr;UltraOv::waitDraw=nullptr;
                if(event==Broken){a=lost;return "Funkfehler";}
                if(event!=None || (a!=UltraDp::Refresh && a!=UltraDp::SwipeNext && a!=UltraDp::SwipePrev))break;
            }
            return nullptr;
        },"Anlernen");
        return a;
    }
    // After listen() with event Good, the radio is off. The best burst, whole frames (ultra_learn.h).
    const char *store(const String &dst,String &name,uint32_t &mark){
        LiveRec::Live &l=*s.live;
        if(!setupSdCard())return "SD fehlt";
        for(const String &p:{dst,String(dst+"tmp")})if(SD.exists(p) && !SD.remove(p))return "SD Schreibfehler";
        const uint32_t hz=uint32_t(l.khz)*1000;uint32_t count=0;
        const uint32_t part=LiveRec::bestBurst(s.clean,l.edges,count);
        UltraLearn::Trim trim;
        if(!l.fsk)LiveRec::burst(s.clean,l.edges,part,[&](bool on,uint64_t us){trim.add(on,us);});
        uint32_t i=0,n=0;uint64_t span=0;Mark m;      // of the file, so that fileMark() finds the same
        const char *e=LiveRec::writeSub(dst,hz,l.preset(),[&](auto f){
            LiveRec::burst(s.clean,l.edges,part,[&](bool on,uint64_t us){if(trim.use(i++)){f(on,us);m.add(on,uint32_t(min<uint64_t>(us,4000000)));++n;span+=us;}});});
        if(e)return e;
        name=LiveRec::recognise(s.clean,l.edges,hz,l.preset(),part);
        mark=l.fsk?0:m.get();           // FSK keys may start every press with the same short packet
        Serial.printf("[Learn] bursts=%lu frames=%lu from=%lu kept=%lu ms=%lu name=%s mark=%08lX\n",(unsigned long)count,(unsigned long)trim.frames,
            (unsigned long)trim.first(),(unsigned long)n,(unsigned long)(span/1000),name.length()?name.c_str():"-",(unsigned long)mark);
        return nullptr;
    }
};
// The same mark from a key that is already on the card. 0 = unknown, never equal.
static uint32_t fileMark(const String &path){
    File f=SD.open(path,FILE_READ);
    if(!f || f.isDirectory())return 0;
    UltraSub::Summary meta;UltraSubTx::Loaded l;
    const char *e=UltraSubTx::loadFile(f,meta,l,true);
    f.close();
    if(e || l.plan.mod==UltraSubRaw::Fsk)return 0;
    Mark m;
    for(size_t i=0;i<l.plan.n;++i)m.add(l.plan.seg[i]>0,uint32_t(abs(l.plan.seg[i])));
    return m.get();
}
} // namespace Finder
} // namespace UltraMeter
