// Receive-only SX1262 level meter. The Ultra runs one foreground tool at a time.
#include "core/bus_HAL.h"
#include <RadioLib.h>
#include <atomic>
#include "ultra_profile.h"
#include "ultra_ook.h"   // liri9: OOK pulse analysis (pure C++)
#include "ultra_ook_trig.h"   // liri18-trig: wait for a pulse (pure C++)
#include "ultra_rec_dir.h"    // liri22: /SubGHz/Aufnahmen/<NNN TT.MM>/ (pure C++)
#include "ultra_ook_sub.h"    // liri22: Impulse saves .sub directly (pure C++)
#include "ultra_sub_raw.h"    // liri22: same checks as Senden before writing .sub
extern bool prepareBoardLoRaRadio();
extern bool ultraSelectAntenna(bool usb);
extern int getLoraBusyPin();
extern int getLoraIrqPin();
extern SX1262 *lora1262;
extern SX1276 *lora1276;
extern int ultraTextWidth(const String &);
extern void ultraHapticTick();
// liri23: send a saved .sub with the radio this tool already owns (defined in ultra_send.inc).
extern const char *ultraLiveSend(Module &mod,SX1262 &radio,const char *path);
#include <algorithm>

// 14g2: tap latch from boards/lilygo-t-watch-ultra/interface.cpp (global scope).
extern volatile uint32_t ultraTapSeq;
extern volatile int ultraTapX,ultraTapY;
namespace UltraMeter {
constexpr uint32_t period=100, duration=120000;
constexpr int columns=121;
constexpr int firstKHz=150000,lastKHz=960000;
static bool inBand(int khz){return khz>=firstKHz && khz<=lastKHz;}
struct MHz {
    char text[12];
    explicit MHz(int khz,char separator=','){
        snprintf(text,sizeof(text),"%d%c%03d",khz/1000,separator,khz%1000);
        for(int i=6;i>=5 && text[i]=='0';--i)text[i]=0;
    }
};
constexpr uint16_t mint=0x7739, orange=0xfcaa, slate=0x10e5, sea=0x1145, muted=0xa598;
constexpr uint16_t white=0xffff, grid=0x29e8;

// Half-dB magnitudes straight from GetRssiInst. Zero marks a missing sample.
struct Trace {
    uint8_t values[columns]={},kinds[columns]={};
    uint8_t peak=255;
    int head=0;
    uint32_t epoch=0, bucket=0;
    void add(uint32_t now,uint8_t raw,uint8_t kind=0){
        if(!values[head]) epoch=now;
        const uint32_t slot=(now-epoch)/period;
        if(slot-bucket>=columns){
            memset(values,0,sizeof(values));memset(kinds,0,sizeof(kinds));
            bucket=slot;
        }
        while(bucket<slot){
            head=(head+1)%columns;
            values[head]=0;kinds[head]=0;
            ++bucket;
        }
        values[head]=raw;kinds[head]=kind;
        if(raw<peak) peak=raw;
    }
    uint8_t kindAt(int age) const {return kinds[(head+columns-age)%columns];}
    uint8_t eventAt(int age) const {return kindAt(age)&127;}
    int at(int age) const {return values[(head+columns-age)%columns];}
};
#include "ultra_record.inc"
struct Focus {
    uint32_t since=0;
    int raw=0,age=0;
    uint8_t kind=0;
    bool active() const {return raw && millis()-since<5000;}
    void select(const Trace &t,int index){
        int best=-1;
        for(int i=max(0,index-5);i<=min(columns-1,index+5);++i){
            if(!t.at(i))continue;
            if(best<0 || t.at(i)<t.at(best) ||
               (t.at(i)==t.at(best) && abs(i-index)<abs(best-index)))best=i;
        }
        // Prefer a decoded frame close to the tap, not an unrelated stronger level.
        for(int d=5;d>=0;--d)for(int i:{index+d,index-d}){
            if(i<0 || i>=columns)continue;
            const int k=t.eventAt(i);
            if(k && k!=InvalidFrame)best=i;
        }
        raw=best<0?0:t.at(best);
        if(!raw)return;
        age=best;kind=t.kindAt(best);since=millis();
        Serial.printf("[LiveSD] detail age=%d raw=%d type=%d\n",age,raw,kind);
    }
};
struct View {
    Focus focus;
    int mode=2; // auto: alternate LoRa and FSK, never infer modulation from MHz; 3 = OOK (liri23)
    bool fsk=false;
    uint32_t rate=0;   // liri23: OOK samples per second
    bool recording=false,partial=false;
    uint32_t page=0,pages=0;
    int count=columns;
    const char *note=nullptr;
};
struct Layout {
    int w,h;
    int step() const {return (w-68+9)/3;}
    int left(int i) const {return 34+i*step();}
    int top() const {return h-121;}
    int hit(int x,int y) const {
        if(y>=top() && y<top()+63)
            for(int i=0;i<3;i++) if(x>=left(i) && x<left(i)+step()-9) return i;
        return -1;
    }
};

static bool antennaHit(int x,int y){
    return x>=int(tftWidth)-148 && x<int(tftWidth)-34 && y>=15 && y<63;
}
static void header(const char *title,const char *timer,bool usb){
    const int x=int(tftWidth)-148;
    ultraText(title,118,39,164,mint,0);
    ultraText(timer,(194+x)/2,39,66,muted,0);
    const uint16_t color=usb?orange:mint;
    tft.fillRoundRect(x,15,114,48,18,sea);
    tft.drawRoundRect(x,15,114,48,18,color);
    for(int i=0;i<2;i++){
        tft.drawFastVLine(x+19+i,32,17,color);
        tft.drawLine(x+12+i,30,x+19+i,39,color);
        tft.drawLine(x+26+i,30,x+19+i,39,color);
    }
    ultraText(usb?"USB-C":"Intern",x+69,39,82,color,sea);
}
static void paint(const Trace &trace,int selected,uint32_t remaining,bool usb,const View &view=View{}){
    GuitionCanvasGuard frame;
    const Layout box{int(tftWidth),int(tftHeight)};
    const int w=box.w,h=box.h,cx=w/2;
    tft.fillScreen(0);
    char buf[24];
    const unsigned seconds=(remaining+999)/1000;
    snprintf(buf,sizeof(buf),"%u:%02u",seconds/60,seconds%60);
    {
        const uint16_t ink=view.recording?0xfaaa:mint;
        header("",view.recording?(seconds>=3600?"REC":buf):"",usb);
        if(!view.recording){
            int x=(194+w-148)/2;
            tft.fillRoundRect(x-31,15,62,48,16,slate);
            ultraText(view.mode==2?"Auto":view.mode==3?"OOK":view.fsk?"FSK":"LoRa",x,39,60,mint,slate);
        }
        tft.fillRoundRect(34,15,160,48,17,sea);
        tft.fillCircle(53,39,6,0xfaaa);
        if(view.recording && seconds>=3600)snprintf(buf,sizeof(buf),"Stopp %uh",seconds/3600);
        ultraText(view.recording?(seconds>=3600?buf:"Stopp"):"Aufnahme",124,39,132,ink,sea);
    }

    // Reuse the large watch face numerals at half size.
    const int cy=h>420?100:91;
    const bool focused=view.focus.active();
    int event=-1;
    for(int i=0;i<30;++i){
        const int k=trace.eventAt(i);
        if(k && k!=InvalidFrame){event=i;break;}
        if(event>=0)continue;
        if(k==InvalidFrame){event=i;continue;}
        if(i+1<columns && trace.at(i) && trace.at(i+1) && trace.at(i)+22<trace.at(i+1)){
            event=i;
        }
    }
    const int db=((focused?view.focus.raw:trace.at(0))+1)/2;
    snprintf(buf,sizeof(buf),"%d",db);
    const int numberX=cx-68;
    tft.fillRoundRect(numberX-(db>=100?86:db>=10?66:45),cy-3,19,6,3,white);
    Watch::label(buf,numberX,cy+26,white,0,true,0,2);
    ultraText("dBm",cx+23,cy+16,58,muted,0);
    tft.drawFastVLine(cx+63,cy-21,42,grid);
    if(focused || event>=0){
        const int age=focused?view.focus.age:event;
        const int k=focused?(view.focus.kind&127):trace.eventAt(age);
        ultraText(kindName(k),cx+111,cy-14,90,k==TestFrame?mint:k==Level?muted:orange,0);
        unsigned tenths=age+(focused?(millis()-view.focus.since)/100:0);
        snprintf(buf,sizeof(buf),"-%u.%us",tenths/10,tenths%10);
        ultraText(buf,cx+111,cy+14,92,muted,0);
    }else{
        ultraText("Max",cx+111,cy-14,78,muted,0);
        snprintf(buf,sizeof(buf),"-%d",(trace.peak+1)/2);
        ultraText(buf,cx+111,cy+14,78,orange,0);
    }

    const int top=h>420?146:127,bottom=box.top()-10;
    tft.fillRoundRect(34,top,w-68,bottom-top,18,slate);
    const int x0=104,x1=w-52,y0=top+19,y1=bottom-41;
    for(int i=0;i<3;i++){
        int y=y0+(y1-y0)*i/2;
        snprintf(buf,sizeof(buf),"-%d",30+i*50);
        ultraText(buf,69,y,61,muted,slate);
        tft.drawFastHLine(x0,y,x1-x0+1,grid);
    }
    for(int i=1;i<4;i++){
        int x=x0+(x1-x0)*i/4;
        for(int y=y0+3;y<y1;y+=6) tft.drawFastVLine(x,y,2,grid);
    }
    if(view.note)ultraText(view.note,cx,bottom-19,w-88,orange,slate);
    else {
      ultraText("-12 s",x0+24,bottom-19,66,muted,slate);
      {
        if(view.mode==3){
            snprintf(buf,sizeof(buf),"OOK %luk/s",(unsigned long)((view.rate+500)/1000));
            ultraText(buf,(x0+x1)/2,bottom-19,110,muted,slate);
        }else if(view.recording || view.mode==2)
            ultraText(view.fsk?"FSK":"LoRa",(x0+x1)/2,bottom-19,80,muted,slate);
        else {
            snprintf(buf,sizeof(buf),"%u:%02u",seconds/60,seconds%60);
            ultraText(buf,(x0+x1)/2,bottom-19,80,muted,slate);
        }
      }
      ultraText("Jetzt",x1-24,bottom-19,66,muted,slate);
    }
    int px=0,py=0;
    for(int age=columns-1;age>=0;--age){
        int raw=trace.at(age);
        if(!raw){px=0;continue;}
        const int x=x1-age*(x1-x0)/(columns-1);
        const int y=y0+max(0,raw-60)*(y1-y0)/200;
        if(px) for(int d=-1;d<=1;d++) tft.drawLine(px,py+d,x,y+d,mint);
        else tft.fillCircle(x,y,1,mint);
        if(trace.eventAt(age)) tft.fillCircle(x,y,5,trace.eventAt(age)==TestFrame?white:orange);
        if(!age && !trace.eventAt(age)) tft.fillCircle(x,y,5,mint);
        px=x;py=y;
    }
    for(int i=0;i<3;i++){
        const int x=box.left(i),y=box.top(),bw=box.step()-9;
        const uint16_t bg=i==0?sea:slate;
        tft.fillRoundRect(x,y,bw,63,16,bg);
        if(!i){
            tft.drawRoundRect(x,y,bw,63,16,mint);
            ultraText(MHz(selected).text,x+bw/2,y+19,bw-6,mint,bg);
            ultraText("MHz",x+bw/2,y+44,bw-10,muted,bg);
        }else ultraText(i==1?"Favoriten":"Suchlauf",x+bw/2,y+31,bw-6,view.recording?muted:white,bg);
    }
    ultraPaintNav(true,0,false);
}

constexpr int switchAntenna=-2;
constexpr int toggleRecord=-3,changeMode=-4;
// 14g2: taps released while this loop draws or writes SD survive the 85 ms input clear.
static uint32_t seenTap=0;
static void forgetTaps(){seenTap=ultraTapSeq;}
constexpr int editFreq=-5,editFav=-6,scanBand=-7;
struct TuneInput {int x,y,dir;bool tap,back;};
static TuneInput meterInput(){
    inputLock();
    bool tapped=touchPoint.pressed;
    const bool back=EscPress||SelPress;
    int x=touchPoint.x,y=touchPoint.y;
    if(ultraTapSeq!=seenTap){
        if(!tapped){tapped=true;x=ultraTapX;y=ultraTapY;}
        seenTap=ultraTapSeq;
    }
    int direction=(NextPagePress||NextPress)?1:(PrevPagePress||PrevPress)?-1:0;
    touchPoint.Clear();
    EscPress=false; SelPress=false; NextPress=false; PrevPress=false;
    NextPagePress=false; PrevPagePress=false; AnyKeyPress=false; SerialCmdPress=false;
    inputUnlock();
    return {x,y,direction,tapped && !ultraOverlayBusy(),back};
}
static int choice(int selected){
    const auto key=meterInput();
    int x=key.x,y=key.y,direction=key.dir;
    if(key.back) return -1;
    if(key.tap){
        const int mx=(194+int(tftWidth)-148)/2;
        if(!ultraOverlayBusy() && x>=mx-31 && x<mx+31 && y>=15 && y<63)return changeMode;
        if(!ultraOverlayBusy() && x>=34 && x<194 && y>=15 && y<63)return toggleRecord;
        if(!ultraOverlayBusy() && y>=(tftHeight>420?146:127) && y<tftHeight-131 && x>=96 && x<tftWidth-40)
            return 10+max(0,min(columns-1,((int(tftWidth)-52-x)*(columns-1)+(int(tftWidth)-156)/2)/(int(tftWidth)-156)));
        if(antennaHit(x,y) && !ultraOverlayBusy()) return switchAntenna;
        const int nav=ultraNavHit(x,y);
        if(nav==1) return -1;
        if(nav>=0) direction=nav-1;
        else {
            const Layout box{int(tftWidth),int(tftHeight)};
            const int index=box.hit(x,y);
            if(index>=0) return editFreq-index;
        }
    }
    if(!direction)return selected;
    // Keep the three original shortcuts on the footer arrows.
    if(direction>0)return selected==868100?868300:selected==868300?868500:868100;
    return selected==868500?868300:selected==868300?868100:868500;
}

#include "ultra_tune.inc"

// LoRa SF9 / BW125. Confirm a packet before assigning any format. Discard payloads.
struct Received {
    uint8_t data[UltraPacket::bytes]={};
    int dbm=0;
    bool valid=false;
};
// Aggregate rapid level polls for display. A valid packet takes priority over
// noise or a CRC error. The 100-ms file format remains compatible with liri5.
struct Interval {
    uint8_t raw=0,kind=0;
    void observe(uint8_t level,uint8_t event){
        const uint8_t k=event&127,prev=kind&127;
        if(!raw || k==TestFrame || (k && k!=InvalidFrame && prev!=TestFrame) ||
           ((!prev || prev==InvalidFrame) && (level<raw || k==InvalidFrame))){
            raw=level;kind=event;
        }
    }
};
static const char *frame(Module &mod,SX1262 &radio,uint8_t &kind,uint8_t &strength,int channel,bool fsk=false,Received *rx=nullptr){
    uint8_t flags[2]={};
    if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_IRQ_STATUS,flags,2)!=RADIOLIB_ERR_NONE)return "SPI Lesefehler";
    const uint16_t irq=uint16_t(flags[0])*256+flags[1];
    const uint16_t bad=RADIOLIB_SX126X_IRQ_CRC_ERR|RADIOLIB_SX126X_IRQ_HEADER_ERR;
    if(!(irq & (RADIOLIB_SX126X_IRQ_RX_DONE|bad|RADIOLIB_SX126X_IRQ_TIMEOUT)))return nullptr;
    if(radio.standby()!=RADIOLIB_ERR_NONE)return "Funkfehler";
    kind=InvalidFrame;
    if((irq&RADIOLIB_SX126X_IRQ_RX_DONE) && !(irq&bad)){
        uint8_t info[2]={},status[3]={},cr=0;
        bool crc=fsk;
        if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RX_BUFFER_STATUS,info,2)!=RADIOLIB_ERR_NONE ||
           (!fsk && radio.getLoRaRxHeaderInfo(&cr,&crc)!=RADIOLIB_ERR_NONE) ||
           mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_PACKET_STATUS,status,3)!=RADIOLIB_ERR_NONE)return "SPI Lesefehler";
        if(crc && info[0]){
            uint8_t buf[255];
            int rc=radio.readData(buf,info[0]);
            if(rc==RADIOLIB_ERR_NONE){
                kind=fsk?FskFrame:channel==868300 && cr==3 && !UltraPacket::validate(buf,info[0])?TestFrame:LoRaFrame;
                strength=fsk?status[2]:status[0];
                if(rx && !rx->valid && kind==TestFrame && strength){
                    memcpy(rx->data,buf,UltraPacket::bytes);
                    rx->dbm=-(int(strength)+1)/2;rx->valid=true;
                }
                Serial.printf("[LiveSD] RX channel=%s MHz format=%s bytes=%u\n",
                              MHz(channel).text,kindName(kind),unsigned(info[0]));
            }else if(rc!=RADIOLIB_ERR_CRC_MISMATCH)return "Paket Lesefehler";
        }
    }
    if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Empfangsfehler";
    return nullptr;
}
static const char *measure(Module &mod,SX1262 &radio,Received *rx){
    int selected=868300;
    Favourites favourites;
    favourites.load();
    if(radio.begin(UltraPacket::profile())!=RADIOLIB_ERR_NONE)return "SX1262 fehlt";
    Trace trace;
    Recorder rec;
    View view;
    Interval interval;
    uint32_t polls=0,slots=0,lastDraw=0;
    // liri23: OOK mode. Declared before the lambdas so it stops before the radio is released.
    LiveOok::Sampler sampler;
    Pulse::Store store;
    uint32_t ookMs=0,ookSaved=0,ookSeen=0;
    static char ookNote[48];
    static char sendable[112];sendable[0]=0;
    auto finish=[&](){
        // Preserve the last fraction of a slot when the user stops before a redraw.
        if(rec.active && interval.raw && rec.block.count){
            const int i=rec.block.count-1;
            Interval tail{rec.block.raw[i],rec.block.kind[i]};
            tail.observe(interval.raw,interval.kind);
            rec.block.raw[i]=tail.raw;rec.block.kind[i]=tail.kind;
            interval=Interval{};
        }
        return rec.finish(true);
    };
    auto report=[&](){
        Serial.printf("[LiveSD] polls=%lu slots=%lu ms=%lu TW14=%u\n",
           (unsigned long)polls,(unsigned long)slots,(unsigned long)(millis()-rec.started),unsigned(rx && rx->valid));
    };
    uint32_t start=millis(),message=0,lastStatus=UINT32_MAX;
    bool tune=true,usb=false;
    uint32_t switched=start;
    auto mode=[&](bool fsk)->bool{
        if(radio.standby()!=RADIOLIB_ERR_NONE)return false;
        const float mhz=selected/1000.0f;
        if(fsk){
            ConfigFSK_t cfg;
            cfg.frequency=mhz;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;
            cfg.receiverBandwidth=156.2f;cfg.preambleLength=16;cfg.power=-9;
            if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return false;
        }else{
            auto cfg=UltraPacket::profile();
            cfg.frequency=mhz;
            if(radio.begin(cfg)!=RADIOLIB_ERR_NONE)return false;
        }
        view.fsk=fsk;tune=true;switched=millis();
        Serial.printf("[LiveSD] mode=%d modem=%s\n",view.mode,fsk?"FSK":"LoRa");
        return true;
    };
    auto run=[&]()->const char*{
      while(!ultraStopping() && !returnToMenu && (rec.active || millis()-start<duration)){
        int target=choice(selected);
        // liri23: every radio change below needs the SPI bus and the chip without the sampler.
        // The overlay painter runs on core 0 below the sampler: pause while it is open.
        if(sampler.running() && ((target!=selected && !(target>=10 && target<10+columns)) || ultraOverlayBusy())){
            sampler.halt();tune=true;
        }
        if(target>=10 && target<10+columns && view.mode==3 && sendable[0] && millis()-message<15000){
            // liri23: tap on the graph while «Senden» shows: send the signal just saved.
            sampler.halt();
            const char *err=ultraLiveSend(mod,radio,sendable);
            Serial.printf("[LiveOOK] send %s -> %s\n",sendable,err?err:"ok");
            snprintf(ookNote,sizeof(ookNote),"%s",err?err:"Gesendet");
            sendable[0]=0;
            if(!mode(true))return "Profilfehler";
            view.note=ookNote;message=millis();lastDraw=0;
            forgetTaps();
        }else if(target>=10 && target<10+columns){
            view.focus.select(trace,target-10);
        }else if(target==toggleRecord){
            if(rec.active){
                report();
                bool ok=finish();
                start=millis();
                view.note=ok?strrchr(rec.path,'/')+1:"SD Schreibfehler";
                ultraToolStatus(MHz(selected).text);
            }else{
                // Discard pending IRQs and old levels. Take sample zero BEFORE SD setup.
                if(radio.standby()!=RADIOLIB_ERR_NONE || radio.startReceive()!=RADIOLIB_ERR_NONE)
                    return "Empfangsfehler";
                delay(12);
                uint8_t first=0;
                if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&first,1)!=RADIOLIB_ERR_NONE || !first)
                    return "Messfehler";
                trace=Trace{};view.focus=Focus{};interval=Interval{};
                switched=millis();polls=slots=1;
                trace.add(switched,first,view.fsk?128:0);
                view.note=rec.begin(trace,selected,usb,switched);
                lastStatus=UINT32_MAX;
                if(view.mode==3){tune=true;ookMs=switched;ookSaved=0;}
            }
            message=millis();
        }else if(target==-1)break;
        else if(rec.active && target!=selected){
            view.note="Aufnahme läuft";message=millis();
        }else if(target==changeMode){
            int next=(view.mode+1)%4;view=View{};view.mode=next;
            if(!mode(next==1 || next==3))return "Profilfehler";
            trace=Trace{};interval=Interval{};
        }else if(target==switchAntenna || target!=selected){
            if(radio.standby()!=RADIOLIB_ERR_NONE)return "Funkfehler";
            if(target==switchAntenna){
                if(!ultraSelectAntenna(!usb))return "Antennenfehler";
                usb=!usb;
            }else{
                if(target<=editFreq){
                    const int panel=target;
                    target=selected;
                    bool modem=false;
                    const char *err=tunePanel(mod,radio,favourites,panel,target,usb,modem);
                    // liri9: Impulse switched to its own GFSK setup and the internal antenna.
                    if(modem && !mode(view.fsk) && !err)err="Profilfehler";
                    if(err)return err;
                    if(ultraStopping() || returnToMenu)break;
                    start=millis();
                }
                if(!inBand(target) || radio.setFrequency(target/1000.0f)!=RADIOLIB_ERR_NONE)return "Kanalfehler";
                Serial.printf("[Tune] fixed=%d kHz\n",target);
                selected=target;
            }
            trace=Trace{};interval=Interval{};view.focus=Focus{};view.note=nullptr;tune=true;switched=millis();
        }
        if(tune){
            if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Empfangsfehler";
            tune=false;
            if(!rec.active)ultraToolStatus(MHz(selected).text);
            delay(12);
            if(view.mode==3){
                if(ultraOverlayBusy())tune=true;   // restart after the overlay closes
                else if(!sampler.start())return "OOK: RAM/SPI fehlt";
                ookMs=millis();
            }
        }
        const uint32_t now=millis();
        if((!rec.active && now-start>=duration) || ultraStopping())break;
        if(view.mode==3){
            UltraLiveOok::Column c;
            bool fresh=false;
            while(sampler.s.cols.get(c)){
                ookMs+=period;
                trace.add(ookMs,c.raw,128);++slots;++polls;fresh=true;
                if(rec.active){
                    if(const char *err=rec.append(trace)){rec.finish(lowBattery());return err;}
                }
            }
            UltraLiveOok::Event e;
            while(sampler.s.events.get(e)){
                ++ookSeen;
                uint32_t pulses=0;char name[40]={};
                const char *err=LiveOok::handle(sampler,e,store,selected,rec.active,name,sizeof(name),pulses);
                if(err)snprintf(ookNote,sizeof(ookNote),"%s",err);
                else if(rec.active){
                    ++ookSaved;
                    if(Pulse::lastSub[0]){
                        snprintf(sendable,sizeof(sendable),"%s",Pulse::lastSub);
                        snprintf(ookNote,sizeof(ookNote),"%lu: %s  Tippen=Senden",(unsigned long)ookSaved,name);
                    }else snprintf(ookNote,sizeof(ookNote),"%lu: %s",(unsigned long)ookSaved,name);
                }
                else snprintf(ookNote,sizeof(ookNote),"%s",name);
                view.note=ookNote;message=millis();fresh=true;
            }
            view.rate=sampler.rateHz;
            if(fresh){
                if(rec.active){
                    unsigned sec=(now-rec.started)/1000;
                    if(lastStatus!=sec){
                        char buf[24];snprintf(buf,sizeof(buf),"REC %u:%02u",sec/60,sec%60);
                        ultraToolStatus(buf);lastStatus=sec;
                    }
                }
                if(now-message>(sendable[0]?15000u:4000u)){view.note=nullptr;sendable[0]=0;}
                view.recording=rec.active;
                if(!ultraOverlayBusy() && (slots<3 || now-lastDraw>=150)){
                    paint(trace,selected,rec.active?now-rec.started:duration-(now-start),usb,view);
                    lastDraw=now;
                }
            }
            delay(10);
            continue;
        }
        uint8_t raw=0,kind=0,packet=0;
        if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&raw,1)!=RADIOLIB_ERR_NONE || !raw)
            return "Messfehler";
        if(const char *err=frame(mod,radio,kind,packet,selected,view.fsk,rec.active?rx:nullptr))return err;
        interval.observe(packet?packet:raw,kind|(view.fsk?128:0));
        ++polls;
        if(!trace.at(0) || (now-trace.epoch)/period>trace.bucket){
            trace.add(now,interval.raw,interval.kind);
            interval=Interval{};++slots;
            if(rec.active){
                if(const char *err=rec.append(trace)){
                    bool battery=lowBattery();
                    rec.finish(battery);
                    return err;
                }
                unsigned sec=(now-rec.started)/1000;
                if(lastStatus!=sec){
                    char buf[24];snprintf(buf,sizeof(buf),"REC %u:%02u",sec/60,sec%60);
                    ultraToolStatus(buf);lastStatus=sec;
                }
            }
            if(now-message>2300)view.note=nullptr;
            view.recording=rec.active;
            if(rec.active && rx && rx->valid && !view.note)view.note="TW14 im Speicher";
            if(!ultraOverlayBusy() && (slots<3 || now-lastDraw>=180 || trace.eventAt(0))){
                paint(trace,selected,rec.active?now-rec.started:duration-(now-start),usb,view);
                lastDraw=now;
            }
            if(view.mode==2 && millis()-switched>=4000 && !mode(!view.fsk))return "Profilfehler";
        }
        delay(8);
      }
      return nullptr;
    };
    const char *err=run();
    if(!finish())return "SD Schreibfehler";
    return err;
}

// Chat and these tools run synchronously in the single Ultra tool frame.
// Reserve the chip across configuration, reception and shutdown, SD and radio use separate synchronous SPI transactions in this same task.
static std::atomic_flag inUse=ATOMIC_FLAG_INIT;
template<class Run> static bool withRadio(Run run){
    if(inUse.test_and_set()){displayError("Funk belegt",true);return false;}
    struct Release { ~Release(){inUse.clear();} } release;
    const auto &pins=bruceConfigPins.LoRa_bus;
    const int irq=getLoraIrqPin(),busy=getLoraBusyPin();
    if(pins.cs<0 || pins.io0<0 || irq<0 || busy<0 || !prepareBoardLoRaRadio()){
        displayError("Funk nicht bereit",true);return false;
    }
    SPIClass *bus=acquireSPIBus(pins.sck,pins.miso,pins.mosi);
    if(!bus || !bus->begin(pins.sck,pins.miso,pins.mosi)){
        displayError("SPI nicht bereit",true);return false;
    }
    // Chat may leave an IRQ attached after its loop. It reattaches on next entry.
    if(lora1262) lora1262->clearDio1Action();
    if(lora1276) lora1276->clearDio0Action();
    meterBus=bus;   // liri9: direct GetRssiInst reads in Pulse::capture
    struct Forget { ~Forget(){meterBus=nullptr;} } forget;
    ArduinoHal hal(*bus);
    Module mod(&hal,pins.cs,irq,pins.io0,busy);
    SX1262 radio(&mod);
    inputLock();
    const bool swipe=ultraSwipeEnabled;
    // Use direct coordinates for both tools. Legacy touchHeatMap would also
    // translate a tap in the centre into SelPress and a top-right tap into Esc.
    ultraSwipeEnabled=true;
    touchPoint.Clear();
    forgetTaps();
    inputUnlock();
    const char *err=run(mod,radio);
    const int standby=radio.standby();
    const int sleepResult=radio.sleep(false);
    if(standby!=RADIOLIB_ERR_NONE || sleepResult!=RADIOLIB_ERR_NONE) err="Funkstopp prüfen";
    if(!prepareBoardLoRaRadio()) err="Antenne prüfen";
    inputLock();
    ultraSwipeEnabled=swipe;
    touchPoint.Clear();
    NextPagePress=false; PrevPagePress=false;
    inputUnlock();
    if(err && !ultraStopping() && !returnToMenu){
        ultraToolStatus(err);
        displayError(err,false);
        // A timeout behind the watch face must also unwind without a keypress.
        for(int i=0;i<60 && !ultraStopping() && !returnToMenu;++i) delay(20);
    }
    // A long foreground operation can outlast the menu dim timer.
    if(!ultraOverlayBusy() && !ultraStopping() && !returnToMenu) previousMillis=millis();
    return !err && !ultraStopping() && !returnToMenu;
}
static void openMeter(Received *rx=nullptr){
    withRadio([&](Module &mod,SX1262 &radio){return measure(mod,radio,rx);});
}
// liri5: a .rssi recording opens like a player. One cursor step = one 100 ms sample.
// Raw finger contact from the input task (ultraSubContact) drives scrubbing and long presses.
struct Contact {
    volatile bool down=false,missing=false,fresh=false;
    volatile int x=0,y=0,sx=0,sy=0;
    volatile uint32_t since=0,last=0,missAt=0,seq=0;
    void sample(bool d,int px,int py,bool awake,uint32_t now){
        last=now;
        if(d){
            missing=false;
            if(!down){sx=px;sy=py;since=now;fresh=awake;seq=seq+1;down=true;}
            x=px;y=py;return;
        }
        if(!down)return;
        // A single missing sample does not prove release on CST9217.
        if(!missing){missing=true;missAt=now;return;}
        if(now-missAt>=30)down=false;
    }
    bool held(uint32_t now) const {return down && now-last<150;}
};
static Contact contact;
struct Player {
    uint32_t total=1,pos=0,base=0,baseMs=0;
    bool playing=false;
    void seek(int64_t p,uint32_t now){pos=uint32_t(max<int64_t>(0,min<int64_t>(total-1,p)));base=pos;baseMs=now;}
    void play(uint32_t now){if(pos+1>=total)pos=0;playing=true;base=pos;baseMs=now;}
    bool tick(uint32_t now){
        if(!playing)return false;
        uint32_t p=base+(now-baseMs)/period;
        const bool end=p>=total-1;
        if(end){p=total-1;playing=false;}
        const bool changed=p!=pos || end;
        pos=p;
        return changed;
    }
};
struct Plot {
    int w,h,top,bottom,x0,x1,y0,y1;
    Plot():w(tftWidth),h(tftHeight){
        top=h>420?146:127;bottom=h-131;x0=104;x1=w-52;y0=top+19;y1=bottom-41;
    }
    int xAt(int i) const {return x0+i*(x1-x0)/(columns-1);}
    int indexAt(int x) const {return max(0,min(columns-1,((x-x0)*(columns-1)+(x1-x0)/2)/(x1-x0)));}
    bool inBox(int x,int y) const {return x>=34 && x<w-34 && y>=top && y<bottom;}
    int64_t sampleAt(int x,uint32_t total) const {
        return (int64_t(x-x0)*int64_t(total-1)+(x1-x0)/2)/(x1-x0);
    }
    int timelineX(uint32_t s,uint32_t total) const {return x0+int(int64_t(s)*(x1-x0)/max<uint32_t>(1,total-1));}
};
enum : int {NoZone=0,GraphZone,TimelineZone,BackZone,PlayZone,ForwardZone,OtherZone};
static int zoneAt(int x,int y,bool timeline){
    const Plot g;
    if(g.inBox(x,y)) return timeline && y>=g.y1+8?TimelineZone:GraphZone;
    const Layout box{int(tftWidth),int(tftHeight)};
    const int b=box.hit(x,y);
    return b>=0?BackZone+b:OtherZone;
}
static void tenthsText(char *buf,size_t n,uint32_t tenths,bool fraction){
    const unsigned s=tenths/10;
    if(s>=3600) snprintf(buf,n,"%u:%02u:%02u",s/3600,s/60%60,s%60);
    else if(fraction) snprintf(buf,n,"%u:%02u,%u",s/60,s%60,unsigned(tenths%10));
    else snprintf(buf,n,"%u:%02u",s/60,s%60);
}
static void paintHistory(const Trace &trace,int channel,bool usb,const View &v,const Player &pl,const char *note){
    GuitionCanvasGuard frame;
    const Layout box{int(tftWidth),int(tftHeight)};
    const Plot g;
    const int w=g.w,h=g.h,cx=w/2;
    tft.fillScreen(0);
    char buf[40],a[16],b[16];
    snprintf(buf,sizeof(buf),"%s MHz  %s",MHz(channel).text,usb?"USB-C":"Intern");
    ultraText(buf,cx-32,29,w-146,mint,0);
    const int bin=w-64;
    tft.fillRoundRect(bin-26,10,52,49,15,slate);
    tft.drawRoundRect(bin-9,29,19,20,3,orange);
    tft.fillRoundRect(bin-12,24,25,3,1,orange);
    tft.fillRoundRect(bin-5,20,11,3,1,orange);
    for(int i=-3;i<=3;i+=6)tft.drawFastVLine(bin+i,33,12,orange);
    tenthsText(a,sizeof(a),pl.pos,true);
    tenthsText(b,sizeof(b),pl.total,false);
    snprintf(buf,sizeof(buf),"%s / %s%s",a,b,v.partial?"  Teil":"");
    ultraText(buf,cx-32,54,w-146,v.partial?orange:muted,0);

    // Level and packet type at the cursor.
    const int cy=h>420?100:91;
    const int at=int(pl.pos%columns);
    const int raw=trace.values[at];
    const uint8_t kind=trace.kinds[at]&127;
    const int numberX=cx-68;
    if(raw){
        const int db=(raw+1)/2;
        snprintf(buf,sizeof(buf),"%d",db);
        tft.fillRoundRect(numberX-(db>=100?86:db>=10?66:45),cy-3,19,6,3,white);
        Watch::label(buf,numberX,cy+26,white,0,true,0,2);
        ultraText("dBm",cx+23,cy+16,58,muted,0);
    }else ultraText("Lücke",numberX,cy,150,muted,0);
    tft.drawFastVLine(cx+63,cy-21,42,grid);
    ultraText("Format",cx+120,cy-14,104,muted,0);
    const char *name=!raw?"-":kind?kindName(kind):"Unklar";
    ultraText(name,cx+120,cy+14,104,kind==TestFrame?mint:kind?orange:white,0);

    // 12 s page around the cursor.
    tft.fillRoundRect(34,g.top,w-68,g.bottom-g.top,18,slate);
    for(int i=0;i<3;i++){
        const int y=g.y0+(g.y1-g.y0)*i/2;
        snprintf(buf,sizeof(buf),"-%d",30+i*50);
        ultraText(buf,69,y,61,muted,slate);
        tft.drawFastHLine(g.x0,y,g.x1-g.x0+1,grid);
    }
    for(int i=1;i<4;i++){
        const int x=g.x0+(g.x1-g.x0)*i/4;
        for(int y=g.y0+3;y<g.y1;y+=6) tft.drawFastVLine(x,y,2,grid);
    }
    int px=0,py=0;
    for(int i=0;i<v.count;i++){
        const int r=trace.values[i];
        if(!r){px=0;continue;}
        const int x=g.xAt(i),y=g.y0+max(0,r-60)*(g.y1-g.y0)/200;
        if(px) for(int d=-1;d<=1;d++) tft.drawLine(px,py+d,x,y+d,mint);
        else tft.fillCircle(x,y,1,mint);
        if(trace.kinds[i]&127) tft.fillCircle(x,y,5,(trace.kinds[i]&127)==TestFrame?white:orange);
        px=x;py=y;
    }
    const int cxur=g.xAt(at);
    tft.fillRect(cxur-1,g.y0,3,g.y1-g.y0+1,white);
    if(raw) tft.fillCircle(cxur,g.y0+max(0,raw-60)*(g.y1-g.y0)/200,6,white);

    const int ty=g.bottom-19;
    if(note) ultraText(note,cx,ty,w-88,orange,slate);
    else if(v.pages>1){
        // Whole recording: highlighted 12 s window, white dot = cursor.
        snprintf(buf,sizeof(buf),"%lu/%lu",(unsigned long)v.page+1,(unsigned long)v.pages);
        ultraText(buf,69,ty,61,muted,slate);
        tft.fillRoundRect(g.x0,ty-4,g.x1-g.x0,9,4,grid);
        const uint32_t first=v.page*columns,last=min(pl.total-1,first+columns-1);
        const int wx0=g.timelineX(first,pl.total),wx1=g.timelineX(last,pl.total);
        tft.fillRoundRect(wx0,ty-4,max(9,wx1-wx0),9,4,muted);
        tft.fillCircle(g.timelineX(pl.pos,pl.total),ty,8,white);
    }else{
        ultraText("0 s",g.x0+24,ty,66,muted,slate);
        ultraText("12 s",g.x1-24,ty,66,muted,slate);
    }

    // -2 s | play/pause | +2 s; long press: previous peak | from start | next peak.
    for(int i=0;i<3;i++){
        const int x=box.left(i),y=box.top(),bw=box.step()-9,bx=x+bw/2,by=y+31;
        const bool lit=i==1 && pl.playing;
        tft.fillRoundRect(x,y,bw,63,16,lit?sea:slate);
        if(lit){tft.drawRoundRect(x,y,bw,63,16,mint);tft.drawRoundRect(x+1,y+1,bw-2,61,15,mint);}
        if(i!=1){ultraText(i==0?"-2 s":"+2 s",bx,by,bw-8,mint,slate);continue;}
        if(pl.playing){
            tft.fillRoundRect(bx-12,by-13,8,26,2,mint);
            tft.fillRoundRect(bx+4,by-13,8,26,2,mint);
        }else tft.fillTriangle(bx-10,by-14,bx-10,by+14,bx+14,by,mint);
    }
    ultraPaintNav(true,0,false);
}
// Peak = received packet or a level at least 10 dB above the median of its 12 s block.
// Returns the strongest sample of the next run in direction dir, skipping the run under 'from'.
static bool seekPeak(File &f,uint32_t total,uint32_t from,int dir,uint32_t &out){
    Block b;
    uint32_t page=UINT32_MAX;
    int limit=0;
    bool ok=true;
    auto hot=[&](int64_t s,int &raw,int &kind)->bool{
        raw=0;kind=0;
        const uint32_t p=uint32_t(s)/columns;
        if(p!=page){
            if(!readBlock(f,p,b)){ok=false;return false;}
            page=p;
            uint8_t sorted[columns];int n=0;
            for(int i=0;i<b.count;i++) if(b.raw[i]) sorted[n++]=b.raw[i];
            if(n){std::nth_element(sorted,sorted+n/2,sorted+n);limit=int(sorted[n/2])-20;}
            else limit=0;
        }
        const int i=int(uint32_t(s)%columns);
        if(i>=b.count || !b.raw[i]) return false;
        raw=b.raw[i];kind=b.kind[i]&127;
        return kind || raw<=limit;
    };
    int raw=0,kind=0;
    int64_t s=from;
    while(s>=0 && s<int64_t(total) && hot(s,raw,kind) && ok) s+=dir;
    while(ok && s>=0 && s<int64_t(total) && !hot(s,raw,kind) && ok) s+=dir;
    if(!ok || s<0 || s>=int64_t(total)) return false;
    int64_t best=s;int bestRaw=raw;bool packet=kind;
    for(s+=dir;s>=0 && s<int64_t(total) && hot(s,raw,kind) && ok;s+=dir){
        if(packet && !kind) continue;
        if((kind && !packet) || raw<bestRaw){best=s;bestRaw=raw;packet=kind;}
    }
    out=uint32_t(best);
    return true;
}
// Back key/arrow, nav chevrons (previous/next peak). Taps in plot and buttons come from 'contact'.
static int historyKeys(bool busy){
    inputLock();
    bool tapped=touchPoint.pressed;
    int x=touchPoint.x,y=touchPoint.y;
    if(ultraTapSeq!=seenTap){
        if(!tapped){tapped=true;x=ultraTapX;y=ultraTapY;}
        seenTap=ultraTapSeq;
    }
    const bool back=EscPress||SelPress;
    const int direction=NextPress?1:PrevPress?-1:0;
    touchPoint.Clear();
    EscPress=false; SelPress=false; NextPress=false; PrevPress=false;
    NextPagePress=false; PrevPagePress=false; AnyKeyPress=false; SerialCmdPress=false;
    inputUnlock();
    if(back) return -1;
    const Layout box{int(tftWidth),int(tftHeight)};
    if(tapped && !busy && x>=box.w-90 && x<box.w-38 && y>=10 && y<59)return 3;
    if(tapped && !busy && y>=box.top()+63){
        const int nav=ultraNavHit(x,y);
        if(nav==1) return -1;
        if(nav==0) return 1;
        if(nav==2) return 2;
    }
    return direction>0?2:direction<0?1:0;
}
static bool confirmDelete(const String &path){
    const int w=tftWidth,h=tftHeight,cx=w/2,cy=h/2;
    {
        GuitionCanvasGuard frame;
        tft.fillScreen(0);
        ultraText("Aufnahme löschen?",cx,cy-92,w-76,orange,0);
        const String file=path.substring(path.lastIndexOf('/')+1);
        ultraText(file.c_str(),cx,cy-36,w-70,white,0);
        for(int i=0;i<2;++i){
            const int x=i?cx+6:34;
            tft.fillRoundRect(x,cy+18,cx-40,64,18,slate);
            ultraText(i?"Löschen":"Abbrechen",x+(cx-40)/2,cy+50,cx-46,i?orange:mint,slate);
        }
    }
    Serial.printf("[LiveSD] delete?\n");
    const uint32_t start=millis();
    while(!returnToMenu && !ultraStopping() && !ultraOverlayBusy() && millis()-start<10000){
        inputLock();
        const bool back=EscPress || SelPress;
        const bool tap=touchPoint.pressed || seenTap!=ultraTapSeq;
        const int x=touchPoint.pressed?touchPoint.x:ultraTapX,y=touchPoint.pressed?touchPoint.y:ultraTapY;
        forgetTaps();touchPoint.Clear();EscPress=false;SelPress=false;AnyKeyPress=false;SerialCmdPress=false;
        inputUnlock();
        if(back)return false;
        if(tap)return millis()-start>=250 && y>=cy+18 && y<cy+82 && x>=cx+6 && x<w-34;
        delay(15);
    }
    return false;
}
static void review(const String &path){
    File f=SD.open(path,FILE_READ);
    Block block;
    if(!f || f.isDirectory() || !readBlock(f,0,block) || !block.count){
        displayError("Keine Messwerte",true);return;
    }
    View v;
    const size_t stride=block.stride();
    v.pages=f.size()/stride;
    const int channel=block.khz(),usb=block.usb;
    if(v.pages>1000000){displayError("Datei zu gross",true);return;}
    v.partial=f.size()%stride || !readBlock(f,v.pages-1,block) || !block.final;
    if(v.partial && v.pages>1 && !readBlock(f,v.pages-1,block))--v.pages;
    Serial.printf("[Tune] player=%d kHz TWR%u\n",channel,unsigned(block.magic[3]));
    Player pl;
    pl.total=(v.pages-1)*columns+(readBlock(f,v.pages-1,block)?block.count:columns);
    Trace trace;
    uint32_t page=UINT32_MAX;
    auto load=[&](uint32_t p)->bool{
        Block b;
        if(!readBlock(f,p,b) || b.khz()!=channel || b.usb!=usb ||
           !b.count || (b.final && p+1!=v.pages)) return false;
        trace=Trace{};trace.head=columns-1;
        for(int i=0;i<b.count;i++){
            trace.values[i]=b.raw[i];trace.kinds[i]=b.kind[i];
            if(b.raw[i] && b.raw[i]<trace.peak)trace.peak=b.raw[i];
        }
        page=p;v.page=p;v.count=b.count;
        Serial.printf("[LiveSD] page=%lu/%lu samples=%d partial=%d total=%lu\n",(unsigned long)p+1,
                      (unsigned long)v.pages,v.count,v.partial,(unsigned long)pl.total);
        return true;
    };
    if(!load(0)){displayError("Messblock defekt",false);delay(600);f.close();return;}
    inputLock();const bool swipe=ultraSwipeEnabled;ultraSwipeEnabled=true;touchPoint.Clear();forgetTaps();inputUnlock();
    const char *note=nullptr;
    uint32_t noteUntil=0,seenSeq=contact.seq,lastLog=0,loggedPos=UINT32_MAX;
    int zone=NoZone;
    bool fired=false,draw=true,loggedPlay=false;
    auto say=[&](const char *text,uint32_t now){note=text;noteUntil=now+1500;draw=true;};
    auto peak=[&](int dir,uint32_t now){
        uint32_t to=0;
        if(seekPeak(f,pl.total,pl.pos,dir,to)) pl.seek(to,now);
        else say(dir>0?"Keine Spitze danach":"Keine Spitze davor",now);
        draw=true;
    };
    while(!returnToMenu && !ultraStopping()){
        const uint32_t now=millis();
        const bool busy=ultraOverlayBusy();
        const int key=historyKeys(busy);
        if(key==-1)break;
        if(key==3){
            pl.playing=false;zone=NoZone;draw=true;
            const bool confirmed=confirmDelete(path);
            seenSeq=contact.seq;
            if(confirmed && !ultraStopping() && !returnToMenu && !ultraOverlayBusy() &&
               path.substring(path.lastIndexOf('.')+1).equalsIgnoreCase("rssi")){
                f.close();
                const bool ok=sdcardMounted && SD.remove(path) && !SD.exists(path);
                Serial.printf("[LiveSD] delete=%d\n",int(ok));
                if(ok){loopSdSelect="";displaySuccess("Gelöscht",false);}
                else displayError("Löschen fehlgeschlagen",false);
                delay(700);break;
            }
            Serial.printf("[LiveSD] delete cancelled\n");
            continue;
        }
        if(key)peak(key==2?1:-1,now);

        const bool down=!busy && contact.held(now);
        if(busy)zone=NoZone;
        // A very short tap can start and end between two passes: still count it.
        const bool started=!busy && contact.seq!=seenSeq;
        if(started){
            seenSeq=contact.seq;fired=false;
            zone=contact.fresh?zoneAt(contact.sx,contact.sy,v.pages>1):OtherZone;
        }
        if(zone==GraphZone || zone==TimelineZone){
            if(down || started){
                const Plot g;
                const int64_t to=zone==GraphZone?int64_t(page)*columns+g.indexAt(contact.x):g.sampleAt(contact.x,pl.total);
                const uint32_t old=pl.pos;
                pl.seek(to,now);
                if(pl.pos!=old)draw=true;
            }
        }else if(zone>=BackZone && zone<=ForwardZone){
            const bool longPress=down && !fired && now-contact.since>=600;
            if(longPress || (!down && !fired)){
                if(longPress){fired=true;ultraHapticTick();}
                if(zone==PlayZone){
                    if(longPress){pl.seek(0,now);pl.play(now);}
                    else if(pl.playing)pl.playing=false;
                    else pl.play(now);
                }else{
                    const int dir=zone==BackZone?-1:1;
                    if(longPress)peak(dir,now);
                    else pl.seek(int64_t(pl.pos)+dir*20,now);
                }
                draw=true;
            }
        }
        if(!down && zone!=NoZone){zone=NoZone;forgetTaps();}

        if(pl.tick(now))draw=true;
        if(pl.playing)previousMillis=now;
        if(pl.pos/columns!=page){
            const uint32_t old=page;
            if(!load(pl.pos/columns)){
                pl.playing=false;
                pl.seek(pl.pos>old*columns?int64_t(old)*columns+v.count-1:int64_t(old)*columns,now);
                say("Messblock defekt",now);
            }
            draw=true;
        }
        if(note && int32_t(now-noteUntil)>=0){note=nullptr;draw=true;}
        if(busy)draw=true;
        else if(draw){
            paintHistory(trace,channel,usb,v,pl,note);draw=false;
            if(pl.playing!=loggedPlay || (!pl.playing && pl.pos!=loggedPos) || (pl.playing && now-lastLog>=1000)){
                const int at=int(pl.pos%columns);
                Serial.printf("[LiveSD] pos=%lu/%lu raw=%d kind=%d play=%d\n",(unsigned long)pl.pos,
                              (unsigned long)pl.total,trace.values[at],trace.kinds[at]&127,pl.playing);
                loggedPlay=pl.playing;loggedPos=pl.pos;lastLog=now;
            }
        }
        delay(15);
    }
    inputLock();ultraSwipeEnabled=swipe;touchPoint.Clear();inputUnlock();
    f.close();
}
} // namespace UltraMeter
