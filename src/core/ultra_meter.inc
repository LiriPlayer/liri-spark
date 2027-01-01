// Receive-only SX1262 level meter. The Ultra runs one foreground tool at a time.
#include "core/bus_HAL.h"
#include <RadioLib.h>
#include "core/serialcmds.h"
#include <atomic>
#include "ultra_profile.h"
#include "ultra_ook.h"   // liri9: OOK pulse analysis (pure C++)
#include "ultra_ook_trig.h"   // liri18-trig: wait for a pulse (pure C++)
#include "ultra_rec_dir.h"    // liri22: /SubGHz/Aufnahmen/<NNN TT.MM>/ (pure C++)
#include "ultra_live_ook.h"   // liri23: Spsc queue of the poller
#include "ultra_ook_sub.h"    // liri22: Impulse saves .sub directly (pure C++)
#include "ultra_sub_raw.h"    // liri22: same checks as Senden before writing .sub
extern bool prepareBoardLoRaRadio();
extern bool ultraSelectAntenna(bool usb);
#include "ultra_activity.h"
extern int getLoraBusyPin();
extern int getLoraIrqPin();
extern SX1262 *lora1262;
#include "modules/lora/ultra_meshcore.h"
extern SX1276 *lora1276;
extern int ultraTextWidth(const String &);
extern void ultraHapticTick();
// liri23: send a saved .sub with the radio this tool already owns (defined in ultra_send.inc).
extern const char *ultraLiveSend(Module &mod,SX1262 &radio,const char *path);
extern void ultraPaintNavArrows(bool paging,int drag,bool clock);   // E2: meter keeps its arrows
extern int ultraNavHitArrows(int x,int y);
extern void ultraPaintNav(bool paging,int drag,bool clock);
extern int ultraNavHit(int x,int y);
extern void ultraPaintNavLabels(const char *left,const char *right);
extern volatile bool ultraSwipeVertical;
extern int ultraNavPages;
#include <soc/spi_struct.h>
#include <soc/gpio_struct.h>
#include <esp_task_wdt.h>
#include "ultra_rec.h"        // E1: gapless recording (pure C++)
extern volatile bool ultraCore0Busy;   // ultra_stop.inc: the overlay is painted on core 1 meanwhile
void ultraFramePush(bool tool,const char *name);   // ultra_stop.inc
void ultraFramePop();
void ultraRequestHome();
#include "modules/rf/protocols/rf_protocol_engine.h"   // E1: name of a recorded signal
#include <algorithm>
#include <esp_heap_caps.h>
#include <new>
#include <freertos/semphr.h>
namespace UltraMeter {
// Software storage only. The SX1262 length field stays one byte.
struct PacketBuffer {
    uint8_t *data;
    PacketBuffer() : data(static_cast<uint8_t *>(
        heap_caps_malloc(ULTRA_PACKET_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) {}
    PacketBuffer(const PacketBuffer &) = delete;
    PacketBuffer &operator=(const PacketBuffer &) = delete;
    ~PacketBuffer(){free(data);}
};
static_assert(ULTRA_PACKET_BYTES >= RADIOLIB_SX126X_MAX_PACKET_LENGTH, "RX storage too small");
inline uint8_t *fileBuffer(size_t n, bool packet=false){
    const size_t capacity=packet ? ULTRA_PACKET_BYTES : ULTRA_PAYLOAD_BYTES;
    return static_cast<uint8_t *>(heap_caps_malloc(n<capacity?capacity:n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
}
}

// 14g2: tap latch from boards/lilygo-t-watch-ultra/interface.cpp (global scope).
extern volatile uint32_t ultraTapSeq;
extern volatile int ultraTapX,ultraTapY;
namespace UltraMeter {
constexpr uint32_t period=1, duration=600000; // 100ms→50ms→10ms→1ms, 120s→600s (10 min)
constexpr int columns=241; // 121→241: breiteres Zeitfenster
constexpr int firstKHz=150000,lastKHz=960000;
static bool inBand(int khz){return khz>=firstKHz && khz<=lastKHz;}
struct MHz {
    char text[12];
    explicit MHz(int khz,char separator=','){
        snprintf(text,sizeof(text),"%d%c%03d",khz/1000,separator,khz%1000);
        for(int i=6;i>=5 && text[i]=='0';--i)text[i]=0;
    }
};
// Read the active palette at draw time. No cached colours across theme changes.
static uint16_t radioAccent(){
    const auto &p=SparkUI::menu();
    return UltraFace::luma(p.accent)<0.42f?p.secondary:p.accent;
}
constexpr uint16_t orange=0xfcaa;   // warnings only

// Half-dB magnitudes straight from GetRssiInst. Zero marks a missing sample.
struct Trace {
    uint8_t values[columns]={},kinds[columns]={};
    uint8_t peak=255;
    int head=0;
    uint32_t epoch=0, bucket=0;
    void add(uint32_t now,uint8_t raw,uint8_t kind=0,uint32_t step=period){
        if(!values[head]) epoch=now;
        const uint32_t slot=(now-epoch)/step;
        if(step>period && slot==bucket && values[head]){
            if(!((kind|kinds[head])&127) && values[head]<raw)return;
            if((kinds[head]&127) && !(kind&127))return;
        }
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
    bool edges() const {return mode>=3;}      // 3 = OOK, 4 = FSK: gapless recording (ultra_live_rec.inc)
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
    int saveX() const {return w>h?w-148:34;}
    int saveY() const {return w>h?127:top()-49;}
    int saveH() const {return w>h?top()-10-saveY():43;}
    int plotRight(bool save) const {return save && w>h?saveX()-8:w-34;}
    int plotBottom(bool save) const {return save && w<h?saveY()-6:top()-10;}
    bool saveHit(int x,int y) const {return x>=saveX() && x<w-34 && y>=saveY() && y<saveY()+saveH();}
    int hit(int x,int y) const {
        if(y>=top() && y<top()+63)
            for(int i=0;i<3;i++) if(x>=left(i) && x<left(i)+step()-9) return i;
        return -1;
    }
};

static bool antennaHit(int x,int y){
    return x>=int(tftWidth)-158 && x<int(tftWidth)-52 && y>=22 && y<66;
}
static void header(const char *title,const char *timer,bool usb){
    const int x=int(tftWidth)-158;
    ultraText(title,119,44,136,radioAccent(),0);
    ultraText(timer,(176+x)/2,44,72,SparkUI::menu().secondary,0);
    const uint16_t color=usb?orange:radioAccent();
    tft.fillRoundRect(x,22,106,44,18,SparkUI::menu().active);
    tft.drawRoundRect(x,22,106,44,18,color);
    for(int i=0;i<2;i++){
        tft.drawFastVLine(x+19+i,32,17,color);
        tft.drawLine(x+12+i,30,x+19+i,39,color);
        tft.drawLine(x+26+i,30,x+19+i,39,color);
    }
    ultraText(usb?"USB-C":"Intern",x+65,44,78,color,SparkUI::menu().active);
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
        const uint16_t ink=0xfaaa;
        header("",view.recording?(seconds>=3600 || view.edges()?"REC":buf):"",usb);
        if(!view.recording){
            int x=(176+w-158)/2;
            tft.fillRoundRect(x-32,22,64,44,16,SparkUI::menu().surface);
            ultraText(view.mode==2?"Auto":view.mode==3?"OOK":view.fsk?"FSK":"LoRa",x,44,62,radioAccent(),SparkUI::menu().surface);
        }
        tft.fillRoundRect(52,22,124,44,17,SparkUI::menu().active);
        tft.drawRoundRect(52,22,124,44,17,ink);
        if(view.recording && seconds>=3600)snprintf(buf,sizeof(buf),"Stopp %uh",seconds/3600);
        ultraText(view.recording?(seconds>=3600?buf:"Stopp"):"Aufnahme",114,44,118,ink,SparkUI::menu().active);
    }

    // Reuse the large watch face numerals at half size.
    const int cy=h>420?103:96;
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
    tft.fillRoundRect(numberX-(db>=100?86:db>=10?66:45),cy-3,19,6,3,SparkUI::menu().text);
    Watch::label(buf,numberX,cy+26,SparkUI::menu().text,0,true,0,2);
    ultraText("dBm",cx+23,cy+16,58,SparkUI::menu().secondary,0);
    tft.drawFastVLine(cx+63,cy-21,42,SparkUI::menu().edge);
    if(focused || event>=0){
        const int age=focused?view.focus.age:event;
        const int k=focused?(view.focus.kind&127):trace.eventAt(age);
        ultraText(kindName(k),cx+111,cy-14,90,k==TestFrame?radioAccent():k==Level?SparkUI::menu().secondary:orange,0);
        unsigned tenths=age*(view.edges()?100:50)/100+(focused?(millis()-view.focus.since)/100:0);
        snprintf(buf,sizeof(buf),"-%u,%u s",tenths/10,tenths%10);
        ultraText(buf,cx+111,cy+14,92,SparkUI::menu().secondary,0);
    }else{
        ultraText("Max",cx+111,cy-14,78,SparkUI::menu().secondary,0);
        snprintf(buf,sizeof(buf),"-%d",(trace.peak+1)/2);
        ultraText(buf,cx+111,cy+14,78,orange,0);
    }

    const bool showLast=view.edges() && !view.recording;
    if(showLast){
        const auto &p=SparkUI::menu();
        tft.fillRoundRect(box.saveX(),box.saveY(),w-box.saveX()-34,box.saveH(),18,p.active);
        if(w>h){
            const int x=box.saveX()+57,y=box.saveY()+box.saveH()/2;
            ultraText("Letztes",x,y-25,106,p.text,p.active);
            ultraText("Signal",x,y,106,p.text,p.active);
            ultraText("sichern",x,y+25,106,p.text,p.active);
        }else ultraText("Letztes Signal sichern",cx,box.saveY()+21,w-82,p.text,p.active);
    }
    const int top=h>420?146:127,bottom=box.plotBottom(showLast),right=box.plotRight(showLast);
    tft.fillRoundRect(34,top,right-34,bottom-top,18,SparkUI::menu().surface);
    const int x0=104,x1=right-18,y0=top+14,y1=bottom-38;
    for(int i=0;i<3;i++){
        if(i==1 && y1-y0<46)continue; // compact plot: leave the two end labels clear
        int y=y0+(y1-y0)*i/2;
        snprintf(buf,sizeof(buf),"-%d",30+i*50);
        ultraText(buf,69,y,61,SparkUI::menu().secondary,SparkUI::menu().surface);
        tft.drawFastHLine(x0,y,x1-x0+1,SparkUI::menu().edge);
    }
    for(int i=1;i<4;i++){
        int x=x0+(x1-x0)*i/4;
        for(int y=y0+3;y<y1;y+=6) tft.drawFastVLine(x,y,2,SparkUI::menu().edge);
    }
    if(view.note)ultraText(view.note,(34+right)/2,bottom-19,right-54,orange,SparkUI::menu().surface);
    else {
      ultraText(view.edges()?"-24 s":"-12 s",x0+24,bottom-19,72,SparkUI::menu().secondary,SparkUI::menu().surface);
      {
        if(view.edges()){
            snprintf(buf,sizeof(buf),"%luk/s",(unsigned long)((view.rate+500)/1000));
            ultraText(buf,(x0+x1)/2,bottom-19,110,SparkUI::menu().secondary,SparkUI::menu().surface);
        }else if(view.recording || view.mode==2)
            ultraText(view.fsk?"FSK":"LoRa",(x0+x1)/2,bottom-19,80,SparkUI::menu().secondary,SparkUI::menu().surface);
        else {
            snprintf(buf,sizeof(buf),"%u:%02u",seconds/60,seconds%60);
            ultraText(buf,(x0+x1)/2,bottom-19,80,SparkUI::menu().secondary,SparkUI::menu().surface);
        }
      }
      ultraText("Jetzt",x1-24,bottom-19,66,SparkUI::menu().secondary,SparkUI::menu().surface);
    }
    const uint16_t traceInk=radioAccent();
    int px=0,py=0;
    for(int age=columns-1;age>=0;--age){
        int raw=trace.at(age);
        if(!raw){px=0;continue;}
        const int x=x1-age*(x1-x0)/(columns-1);
        const int y=y0+max(0,raw-60)*(y1-y0)/200;
        if(px) for(int d=-1;d<=1;d++) tft.drawLine(px,py+d,x,y+d,traceInk);
        else tft.fillCircle(x,y,1,traceInk);
        if(trace.eventAt(age)) tft.fillCircle(x,y,5,trace.eventAt(age)==TestFrame?SparkUI::menu().text:orange);
        if(!age && !trace.eventAt(age)) tft.fillCircle(x,y,5,traceInk);
        px=x;py=y;
    }
    for(int i=0;i<3;i++){
        const int x=box.left(i),y=box.top(),bw=box.step()-9;
        const uint16_t bg=i==0?SparkUI::menu().active:SparkUI::menu().surface;
        tft.fillRoundRect(x,y,bw,63,16,bg);
        if(!i){
            tft.drawRoundRect(x,y,bw,63,16,radioAccent());
            ultraText(MHz(selected).text,x+bw/2,y+19,bw-6,radioAccent(),bg);
            ultraText("MHz",x+bw/2,y+44,bw-10,SparkUI::menu().secondary,bg);
        }else ultraText(i==1?"Favoriten":"Suchlauf",x+bw/2,y+31,bw-6,view.recording?SparkUI::menu().secondary:SparkUI::menu().text,bg);
    }
    ultraNavPages=1; ultraPaintNav(false,0,false); // E2b: one Back pill; swipe = next favourite
}

constexpr int switchAntenna=-2;
constexpr int toggleRecord=-3,changeMode=-4;
// 14g2: taps released while this loop draws or writes SD survive the 85 ms input clear.
static uint32_t seenTap=0;
static void forgetTaps(){seenTap=ultraTapSeq;}
constexpr int editFreq=-5,editFav=-6,scanBand=-7;
constexpr int nextFav=-8,prevFav=-9;   // E2b: swipe / keys = next or previous favourite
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
    // E2b: a vertical swipe does nothing here; a horizontal one steps through the favourites.
    const bool page=(NextPagePress||PrevPagePress) && !ultraSwipeVertical;
    int direction=(NextPress||(page&&NextPagePress))?1:(PrevPress||(page&&PrevPagePress))?-1:0;
    touchPoint.Clear();
    EscPress=false; SelPress=false; NextPress=false; PrevPress=false;
    NextPagePress=false; PrevPagePress=false; AnyKeyPress=false; SerialCmdPress=false;
    inputUnlock();
    return {x,y,direction,tapped && !ultraOverlayBusy(),back};
}
constexpr int saveLast=-10;
static int choice(int selected,bool showLast){
    const auto key=meterInput();
    int x=key.x,y=key.y,direction=key.dir;
    if(key.back) return -1;
    if(key.tap){
        const Layout layout{int(tftWidth),int(tftHeight)};
        if(showLast && layout.saveHit(x,y))return saveLast;
        const int mx=(176+int(tftWidth)-158)/2;
        if(!ultraOverlayBusy() && x>=mx-32 && x<mx+32 && y>=22 && y<66)return changeMode;
        if(!ultraOverlayBusy() && x>=52 && x<176 && y>=22 && y<66)return toggleRecord;
        const int end=layout.plotRight(showLast)-18,span=end-104;
        if(!ultraOverlayBusy() && y>=(tftHeight>420?146:127) && y<layout.plotBottom(showLast) && x>=96 && x<end+12)
            return 10+max(0,min(columns-1,((end-x)*(columns-1)+span/2)/span));
        if(antennaHit(x,y) && !ultraOverlayBusy()) return switchAntenna;
        const int nav=ultraNavHit(x,y); // E2b: only the Back pill; the footer corners do nothing
        if(nav==1) return -1;
        if(nav<0) {
            const Layout box{int(tftWidth),int(tftHeight)};
            const int index=box.hit(x,y);
            if(index>=0) return editFreq-index;
        }
    }
    if(!direction)return selected;
    return direction>0?nextFav:prevFav; // E2b: resolved against the favourites in measure()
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
static const char *frame(Module &mod,SX1262 &radio,uint8_t *buf,uint8_t &kind,uint8_t &strength,int channel,bool fsk=false,Received *rx=nullptr){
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
            int rc=radio.readData(buf,info[0]);
            if(rc==RADIOLIB_ERR_NONE){
                kind=fsk?FskFrame:channel==868100 && cr==1 && !UltraPacket::validate(buf,info[0])?TestFrame:LoRaFrame;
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
// S20g: RSSI poller. One level per millisecond on core 0, so drawing (~74 ms) and SD work in the tool
// task no longer leave holes in a .rssi recording. The tool task holds 'lock' around every radio
// change; samples wait in the queue with their time stamp. Failure: no task/RAM -> error text.
struct Poller {
    struct Sample{uint32_t ms;uint8_t raw;};
    using Queue=UltraLiveOok::Spsc<Sample,4096>;   // ~4 s of backlog
    Queue *q=nullptr;
    SemaphoreHandle_t lock=nullptr;
    Module *mod=nullptr;
    volatile bool stop=false,done=true,enabled=false;
    volatile uint32_t fails=0;                      // consecutive failed reads
    uint32_t lastMs=0,maxGap=0,holes=0;             // consumer side statistics
    struct Hold{
        SemaphoreHandle_t s;
        explicit Hold(Poller &p):s(p.lock){xSemaphoreTake(s,portMAX_DELAY);}
        ~Hold(){xSemaphoreGive(s);}
    };
    static void loop(void *arg){
        Poller &p=*static_cast<Poller*>(arg);
        while(!p.stop){
            xSemaphoreTake(p.lock,portMAX_DELAY);
            if(p.enabled && !p.stop){
                uint8_t raw=0;
                if(p.mod->SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&raw,1)==RADIOLIB_ERR_NONE && raw){
                    p.q->put({uint32_t(millis()),raw});p.fails=0;
                }else p.fails=p.fails+1;
            }
            xSemaphoreGive(p.lock);
            vTaskDelay(1);
        }
        p.done=true;
        vTaskDelete(nullptr);
    }
    bool start(Module &m){
        mod=&m;
        void *mem=heap_caps_malloc(sizeof(Queue),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!mem)return false;
        q=new(mem) Queue();
        lock=xSemaphoreCreateMutex();
        if(!lock)return false;
        stop=false;done=false;
        if(xTaskCreatePinnedToCore(loop,"RssiPoll",4096,this,3,nullptr,0)!=pdPASS){done=true;return false;}
        return true;
    }
    // Only while holding 'lock' (or before the task runs).
    void clear(){q->clear();lastMs=0;}
    bool get(Sample &s){
        if(!q->get(s))return false;
        if(lastMs){
            const uint32_t gap=s.ms-lastMs;
            if(gap>maxGap)maxGap=gap;
            if(gap>2)++holes;
        }
        lastMs=s.ms;
        return true;
    }
    ~Poller(){
        stop=true;
        for(int i=0;i<500 && !done;++i)delay(1);
        if(lock && done)vSemaphoreDelete(lock);
        if(done)free(q);
    }
};
static int meterKHz=868100,meterMode=3;   // E1: kept while the meter is open again after a recording
static bool meterUsb=false;               // N5: antenna choice, kept the same way
static bool meterLora=false;              // opened from the LoRa menu: LoRa, FSK packets, Auto (25.12.2026)
static const char *measure(Module &mod,SX1262 &radio,Received *rx){
    PacketBuffer packetBuffer;
    if(!packetBuffer.data)return "RAM fehlt";
    int selected=meterKHz;
    Favourites favourites;
    favourites.load();
    if(radio.begin(UltraPacket::profile())!=RADIOLIB_ERR_NONE)return "SX1262 fehlt";
    Trace trace;
    // Keep the 12-second overview independent of the fine-grained recording clock.
    Trace overview;
    Recorder rec;
    View view;view.mode=meterMode;
    struct Remember{int &k;View &v;~Remember(){meterKHz=k;meterMode=v.mode;}} remember{selected,view};
    Interval interval;
    uint32_t polls=0,slots=0,lastDraw=0;
    paint(trace,selected,duration,meterUsb,view);
    Serial.println("[LiveSD] meter painted");
    // E1: OOK mode. The object is handed to openMeter() after a recording, otherwise freed here.
    struct Owner{LiveRec::Live *p;~Owner(){delete p;}} live{new LiveRec::Live};
    uint32_t ookMs=0;
    bool recShown=false;                      // the still picture of a running recording is on screen
    Poller poller;
    if(!poller.start(mod))return "Messtask fehlt";
    uint32_t message=0,lastStatus=UINT32_MAX;
    bool newEvent=false;
    // One level (or packet) into the live traces and the recording.
    auto feed=[&](uint32_t t,uint8_t raw,uint8_t kind)->const char*{
        interval.observe(raw,kind);
        if(trace.at(0) && (t-trace.epoch)/period<=trace.bucket)return nullptr;
        trace.add(t,interval.raw,interval.kind);
        overview.add(t,interval.raw,interval.kind,50);
        if(interval.kind&127)newEvent=true;
        interval=Interval{};++slots;
        if(rec.active){
            if(const char *err=rec.append(trace)){rec.finish(lowBattery());return err;}
            unsigned sec=(t-rec.started)/1000;
            if(lastStatus!=sec){
                char buf[24];snprintf(buf,sizeof(buf),"REC %u:%02u",sec/60,sec%60);
                ultraToolStatus(buf);lastStatus=sec;
            }
        }
        return nullptr;
    };
    auto drain=[&]()->const char*{
        Poller::Sample s;
        while(poller.get(s)){
            ++polls;
            if(const char *err=feed(s.ms,s.raw,view.fsk?128:0))return err;
        }
        return nullptr;
    };
    auto finish=[&](){
        if(!view.edges())drain();   // queued levels belong to the recording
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
        Serial.printf("[LiveSD] polls=%lu slots=%lu ms=%lu TW14=%u maxGap=%lu holes=%lu drop=%lu\n",
           (unsigned long)polls,(unsigned long)slots,(unsigned long)(millis()-rec.started),unsigned(rx && rx->valid),
           (unsigned long)poller.maxGap,(unsigned long)poller.holes,(unsigned long)poller.q->dropped);
    };
    uint32_t start=millis();
    bool tune=true,usb=meterUsb && ultraSelectAntenna(true);   // withRadio() starts on the internal one
    struct Keep{bool &u;~Keep(){meterUsb=u;}} keepAntenna{usb};
    uint32_t switched=start;
    auto mode=[&](bool fsk)->bool{
        poller.enabled=false;   // no levels until the tune block has started reception
        if(radio.standby()!=RADIOLIB_ERR_NONE)return false;
        const float mhz=selected/1000.0f+(view.mode==4?LiveRec::fskAbove:0);
        if(fsk){
            ConfigFSK_t cfg;
            cfg.frequency=mhz;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;
            cfg.receiverBandwidth=view.mode==3?LiveRec::rxBw:view.mode==4?LiveRec::fskBw:156.2f;cfg.preambleLength=16;cfg.power=-9;
            if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return false;
            if(view.edges()){radio.setCRC(0);radio.setSyncWord(nullptr,0);}   // no packets here, levels only
        }else{
            auto cfg=UltraPacket::profile();
            cfg.frequency=mhz;
            if(radio.begin(cfg)!=RADIOLIB_ERR_NONE)return false;
        }
        view.fsk=fsk;tune=true;switched=millis();
        Serial.printf("[LiveSD] mode=%d modem=%s\n",view.mode,fsk?"FSK":"LoRa");
        return true;
    };
    auto recording=[&](){return rec.active || live.p->recording;};
    if((view.mode==1 || view.edges()) && !mode(true))return "Profilfehler";
    auto run=[&]()->const char*{
      while(!ultraStopping() && !returnToMenu && (recording() || millis()-start<duration)){
        uint8_t kind=0,packet=0;
        {
        Poller::Hold hold(poller);   // radio is ours until the end of this block
        int target=choice(selected,view.edges() && !live.p->recording);
        if(target==saveLast){
            if(live.p->sam.running()){
                live.p->last(selected);
                if(!live.p->edges.n){view.note="Kein Signal";message=millis();tune=true;}
                else return nullptr;
            }else{view.note="Noch nicht bereit";message=millis();}
            target=selected;
        }
        if(target==nextFav || target==prevFav){
            const int n=favourites.data.count, at=favourites.find(selected), d=target==nextFav?1:-1;
            target=n<1?selected:favourites.data.freq[at<0?(d>0?0:n-1):(at+d+n)%n];
            Serial.printf("[Meter] swipe fav %d -> %d\n",selected,target);
        }
        const int cmd=ultraRecCmd;
        if(cmd && view.edges()){
            ultraRecCmd=0;
            if(cmd==3 && !live.p->recording && live.p->sam.running()){live.p->last(selected);return nullptr;}
            if(cmd>=firstKHz){if(inBand(cmd))target=cmd;}
            else if(cmd==4 || cmd==5){if(!live.p->recording && view.mode!=cmd-1)target=changeMode;}
            else if((cmd==1)!=live.p->recording)target=toggleRecord;
        }
        // liri23: every radio change below needs the SPI bus and the chip without the sampler.
        // The overlay painter runs on core 0 below the sampler: pause while it is open.
        // While a recording runs nothing pauses the sampler (the overlay is painted on core 1 then).
        if(!live.p->recording && live.p->sam.running() && target!=toggleRecord &&
           ((target!=selected && !(target>=10 && target<10+columns)) || ultraOverlayBusy())){
            live.p->sam.halt();tune=true;
        }
        if(target>=10 && target<10+columns){
            view.focus.select(view.edges()?trace:overview,target-10);
        }else if(target==toggleRecord && view.edges()){
            // One tap starts, the next one stops. No SD access before the stop.
            if(live.p->recording)return nullptr;       // measure() ends the recording, openMeter() saves it
            if(live.p->sam.running()){
                live.p->pump([](uint8_t){});
                live.p->begin(selected);
                // 25.12.2026: every redraw disturbs reception at 868 MHz (measured: ~100 ms of false pulses).
                // The picture is drawn once and stands still until Stop.
                view.focus=Focus{};view.recording=true;view.note="Bild steht, Aufnahme l\303\244uft";
                if(!ultraOverlayBusy())paint(trace,selected,0,usb,view);
                recShown=!ultraOverlayBusy();
                trace=Trace{};ookMs=millis();rec.started=ookMs;
                lastStatus=UINT32_MAX;lastDraw=0;
                Serial.printf("[LiveRec] start kHz=%d floor=%d\n",selected,live.p->cut.floorDbm());
            }
        }else if(target==toggleRecord){
            if(rec.active){
                bool ok=finish();
                report();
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
                trace=Trace{};overview=Trace{};view.focus=Focus{};interval=Interval{};
                poller.clear();poller.maxGap=poller.holes=0;poller.q->dropped=0;
                switched=millis();polls=slots=1;
                trace.add(switched,first,view.fsk?128:0);
                view.note=rec.begin(trace,selected,usb,switched,view.edges());
                // Opening a large SD card can take seconds. Do not encode setup time as lost samples.
                if(rec.active){
                    const uint32_t ready=millis();
                    Serial.printf("[LiveSD] SD setup %lu ms\n",(unsigned long)(ready-switched));
                    rec.started=switched=trace.epoch=ready;
                    if(!view.edges())overview.add(ready,first,view.fsk?128:0,50);
                    view.recording=true;
                    if(!ultraOverlayBusy())paint(trace,selected,0,usb,view);
                }
                lastStatus=UINT32_MAX;
            }
            message=millis();
        }else if(target==-1)break;
        else if(recording() && target!=selected){
            view.note="Aufnahme läuft";message=millis();
        }else if(target==changeMode){
            const int next=meterLora?(view.mode+1)%3:view.mode==3?4:3;
            view=View{};view.mode=next;
            if(!mode(next==1 || view.edges()))return "Profilfehler";
            trace=Trace{};overview=Trace{};interval=Interval{};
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
                if(!inBand(target) || radio.setFrequency(target/1000.0f+(view.mode==4?LiveRec::fskAbove:0))!=RADIOLIB_ERR_NONE)return "Kanalfehler";
                Serial.printf("[Tune] fixed=%d kHz\n",target);
                selected=target;
            }
            trace=Trace{};overview=Trace{};interval=Interval{};view.focus=Focus{};view.note=nullptr;tune=true;switched=millis();
        }
        poller.enabled=!view.edges();
        if(tune){
            if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Empfangsfehler";
            tune=false;
            poller.clear();
            if(!rec.active)ultraToolStatus(MHz(selected).text);
            delay(12);
            if(view.edges()){
                if(ultraOverlayBusy())tune=true;   // restart after the overlay closes
                else {live.p->fsk=view.mode==4;if(!live.p->start())return "Aufnahme: RAM/SPI fehlt";}
                ookMs=millis();
            }
        }
        if(!view.edges()){
            if(const char *err=frame(mod,radio,packetBuffer.data,kind,packet,selected,view.fsk,rec.active?rx:nullptr))return err;
        }
        }   // radio released: the poller measures while we store and draw
        const uint32_t now=millis();
        if((!recording() && now-start>=duration) || ultraStopping())break;
        if(view.edges()){
            LiveRec::Live &l=*live.p;
            bool fresh=false;
            l.pump([&](uint8_t raw){ookMs+=100;trace.add(ookMs,raw?raw:255,128,100);++slots;++polls;fresh=true;});
            view.rate=l.sam.rateHz;view.recording=l.recording;
            if(l.recording){
                if(l.cut.failed)l.why="Speicher voll";
                else if(lowBattery())l.why="Akku schwach";
                if(l.why)return nullptr;
                // No running seconds: every new status text would repaint the clock over the recording.
                if(lastStatus==UINT32_MAX){ultraToolStatus("Aufnahme");lastStatus=0;}
            }else if(now-message>4000)view.note=nullptr;
            if(ultraOverlayBusy())recShown=false;      // redraw once after the overlay
            if(fresh && !ultraOverlayBusy() && (l.recording?!recShown:(slots<3 || now-lastDraw>=150))){
                paint(trace,selected,l.recording?now-rec.started:duration-(now-start),usb,view);
                recShown=l.recording;lastDraw=millis();
            }
            delay(10);
            continue;
        }
        if(poller.fails>=100)return "Messfehler";
        if(const char *err=drain())return err;
        if(packet || kind){
            const uint8_t level=packet?packet:(trace.at(0)?uint8_t(trace.at(0)):0);
            if(level)if(const char *err=feed(millis(),level,kind|(view.fsk?128:0)))return err;
        }
        if(slots){
            if(now-message>2300)view.note=nullptr;
            view.recording=rec.active;
            if(rec.active && rx && rx->valid && !view.note)view.note="TW14 im Speicher";
            if(!ultraOverlayBusy() && trace.at(0) && (slots<3 || now-lastDraw>=180 || newEvent)){
                paint(overview,selected,rec.active?now-rec.started:duration-(now-start),usb,view);
                lastDraw=now;newEvent=false;
            }
            if(view.mode==2 && millis()-switched>=8000){   // 4000→8000
                Poller::Hold hold(poller);
                if(const char *err=drain())return err;     // levels of the old modem
                if(!mode(!view.fsk))return "Profilfehler";
            }
        }
        delay(8);
      }
      return nullptr;
    };
    const char *err=run();
    LiveRec::Live *l=live.p;
    const bool took=l->recording || l->edges.n;
    if(l->recording)l->end();else l->sam.halt();
    if(took){LiveRec::finished=l;live.p=nullptr;}
    if(!finish())return "SD Schreibfehler";
    return err;
}

// Chat and these tools run synchronously in the single Ultra tool frame.
// Reserve the chip across configuration, reception and shutdown, SD and radio use separate synchronous SPI transactions in this same task.
static std::atomic_flag inUse=ATOMIC_FLAG_INIT;
// name: the D+ windows call their tools directly, not through loopOptions. Without this frame the watch takes
// them for a menu: POWER ended a recording instead of showing the face, holding BOOT stopped nothing.
// nullptr = no session (USB tests run in the serial task, frames belong to the loop task).
template<class Run> static bool withRadio(Run run,const char *name=nullptr){
    struct Tool{bool on;explicit Tool(const char *n):on(n){if(on)ultraFramePush(true,n);}~Tool(){if(on)ultraFramePop();}} tool(name);
    // N4: waiting for a key inside the USB task left the watch deaf on USB while the meter was open.
    auto refuse=[](const char *why){
        Serial.printf("[Radio] %s\n",why);
        if(xTaskGetCurrentTaskHandle()!=serialcmdsTaskHandle)displayError(why,true);
        return false;
    };
    if(inUse.test_and_set())return refuse("Funk belegt");
    struct Release { ~Release(){inUse.clear();} } release;
    UltraMC::RadioHold hold;   // MeshCore in the background gives the chip away and takes it back later
    const auto &pins=bruceConfigPins.LoRa_bus;
    const int irq=getLoraIrqPin(),busy=getLoraBusyPin();
    if(pins.cs<0 || pins.io0<0 || irq<0 || busy<0 || !prepareBoardLoRaRadio()){
        return refuse("Funk nicht bereit");
    }
    SPIClass *bus=acquireSPIBus(pins.sck,pins.miso,pins.mosi);
    if(!bus || !bus->begin(pins.sck,pins.miso,pins.mosi)){
        return refuse("SPI nicht bereit");
    }
    // Chat may leave an IRQ attached after its loop. It reattaches on next entry.
    if(lora1262) lora1262->clearDio1Action();
    if(lora1276) lora1276->clearDio0Action();
    meterBus=bus;   // liri9: direct GetRssiInst reads in Pulse::capture
    struct Forget { ~Forget(){meterBus=nullptr;} } forget;
    ArduinoHal hal(*bus,SPISettings(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0));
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
        Serial.printf("[LiveSD] error %s\n",err);
        ultraToolStatus(err);
        displayError(err,false);
        // A timeout behind the watch face must also unwind without a keypress.
        for(int i=0;i<60 && !ultraStopping() && !returnToMenu;++i) delay(20);
    }
    // A long foreground operation can outlast the menu dim timer.
    if(!ultraOverlayBusy() && !ultraStopping() && !returnToMenu) previousMillis=millis();
    return !err && !ultraStopping() && !returnToMenu;
}
static void ultraRecDone(LiveRec::Live &l);
static void openMeter(Received *rx=nullptr,bool lora=false){
    UltraViewing viewing;
    meterUsb=false;meterKHz=868100;meterLora=lora;meterMode=lora?0:3;ultraRecCmd=0;
    for(;;){
        LiveRec::finished=nullptr;
        withRadio([&](Module &mod,SX1262 &radio){return measure(mod,radio,rx);},"Signalmesser");
        LiveRec::Live *l=LiveRec::finished;
        LiveRec::finished=nullptr;
        if(!l)return;
        const bool leave=ultraStopping() || returnToMenu;
        ultraRecDone(*l);                      // saves, shows the result (ultra_sub.inc)
        delete l;
        // Saving a long recording can outlast the 10 s of a stop request: ask again, do not reopen the meter.
        if(leave && !ultraStopping())ultraRequestHome();
        if(leave || ultraStopping() || returnToMenu)return;
    }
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
    uint32_t total=1,pos=0,base=0,baseMs=0,stepMs=100;
    int width=columns;
    bool playing=false;
    void seek(int64_t p,uint32_t now){pos=uint32_t(max<int64_t>(0,min<int64_t>(total-1,p)));base=pos;baseMs=now;}
    void play(uint32_t now){if(pos+1>=total)pos=0;playing=true;base=pos;baseMs=now;}
    bool tick(uint32_t now){
        if(!playing)return false;
        uint32_t p=base+(now-baseMs)/stepMs;
        const bool end=p>=total-1;
        if(end){p=total-1;playing=false;}
        const bool changed=p!=pos || end;
        pos=p;
        return changed;
    }
};
struct Plot {
    int w,h,top,bottom,x0,x1,y0,y1;
    int width;
    explicit Plot(int count=columns):w(tftWidth),h(tftHeight),width(count){
        top=h>420?146:127;bottom=h-131;x0=104;x1=w-52;y0=top+19;y1=bottom-41;
    }
    int xAt(int i) const {return x0+i*(x1-x0)/(width-1);}
    int indexAt(int x) const {return max(0,min(width-1,((x-x0)*(width-1)+(x1-x0)/2)/(x1-x0)));}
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
    const Plot g(pl.width);
    const int w=g.w,h=g.h,cx=w/2;
    tft.fillScreen(0);
    char buf[40],a[16],b[16];
    snprintf(buf,sizeof(buf),"%s MHz  %s",MHz(channel).text,usb?"USB-C":"Intern");
    ultraText(buf,cx-32,29,w-146,radioAccent(),0);
    const int bin=w-64;
    tft.fillRoundRect(bin-26,10,52,49,15,SparkUI::menu().surface);
    tft.drawRoundRect(bin-9,29,19,20,3,orange);
    tft.fillRoundRect(bin-12,24,25,3,1,orange);
    tft.fillRoundRect(bin-5,20,11,3,1,orange);
    for(int i=-3;i<=3;i+=6)tft.drawFastVLine(bin+i,33,12,orange);
    tenthsText(a,sizeof(a),uint64_t(pl.pos)*pl.stepMs/100,true);
    tenthsText(b,sizeof(b),uint64_t(pl.total)*pl.stepMs/100,false);
    snprintf(buf,sizeof(buf),"%s / %s%s",a,b,v.partial?"  Teil":"");
    ultraText(buf,cx-32,54,w-146,v.partial?orange:SparkUI::menu().secondary,0);

    // Level and packet type at the cursor.
    const int cy=h>420?103:96;
    const int at=int(pl.pos%pl.width);
    const int raw=trace.values[at];
    const uint8_t kind=trace.kinds[at]&127;
    const int numberX=cx-68;
    if(raw){
        const int db=(raw+1)/2;
        snprintf(buf,sizeof(buf),"%d",db);
        tft.fillRoundRect(numberX-(db>=100?86:db>=10?66:45),cy-3,19,6,3,SparkUI::menu().text);
        Watch::label(buf,numberX,cy+26,SparkUI::menu().text,0,true,0,2);
        ultraText("dBm",cx+23,cy+16,58,SparkUI::menu().secondary,0);
    }else ultraText("Lücke",numberX,cy,150,SparkUI::menu().secondary,0);
    tft.drawFastVLine(cx+63,cy-21,42,SparkUI::menu().edge);
    ultraText("Format",cx+120,cy-14,104,SparkUI::menu().secondary,0);
    const char *name=!raw?"-":kind?kindName(kind):"Unklar";
    ultraText(name,cx+120,cy+14,104,kind==TestFrame?radioAccent():kind?orange:SparkUI::menu().text,0);

    // 12 s page around the cursor.
    tft.fillRoundRect(34,g.top,w-68,g.bottom-g.top,18,SparkUI::menu().surface);
    for(int i=0;i<3;i++){
        const int y=g.y0+(g.y1-g.y0)*i/2;
        snprintf(buf,sizeof(buf),"-%d",30+i*50);
        ultraText(buf,69,y,61,SparkUI::menu().secondary,SparkUI::menu().surface);
        tft.drawFastHLine(g.x0,y,g.x1-g.x0+1,SparkUI::menu().edge);
    }
    for(int i=1;i<4;i++){
        const int x=g.x0+(g.x1-g.x0)*i/4;
        for(int y=g.y0+3;y<g.y1;y+=6) tft.drawFastVLine(x,y,2,SparkUI::menu().edge);
    }
    int px=0,py=0;
    for(int i=0;i<v.count;i++){
        const int r=trace.values[i];
        if(!r){if(pl.stepMs>1)px=0;continue;}
        const int x=g.xAt(i),y=g.y0+max(0,r-60)*(g.y1-g.y0)/200;
        if(px) for(int d=-1;d<=1;d++) tft.drawLine(px,py+d,x,y+d,radioAccent());
        else tft.fillCircle(x,y,1,radioAccent());
        if(trace.kinds[i]&127) tft.fillCircle(x,y,5,(trace.kinds[i]&127)==TestFrame?SparkUI::menu().text:orange);
        px=x;py=y;
    }
    const int cxur=g.xAt(at);
    tft.fillRect(cxur-1,g.y0,3,g.y1-g.y0+1,SparkUI::menu().text);
    if(raw) tft.fillCircle(cxur,g.y0+max(0,raw-60)*(g.y1-g.y0)/200,6,SparkUI::menu().text);

    const int ty=g.bottom-19;
    if(note) ultraText(note,cx,ty,w-88,orange,SparkUI::menu().surface);
    else if(v.pages>1){
        // Whole recording: highlighted 12 s window, white dot = cursor.
        snprintf(buf,sizeof(buf),"%lu/%lu",(unsigned long)v.page+1,(unsigned long)v.pages);
        ultraText(buf,69,ty,61,SparkUI::menu().secondary,SparkUI::menu().surface);
        tft.fillRoundRect(g.x0,ty-4,g.x1-g.x0,9,4,SparkUI::menu().edge);
        const uint32_t first=v.page*pl.width,last=min(pl.total-1,first+pl.width-1);
        const int wx0=g.timelineX(first,pl.total),wx1=g.timelineX(last,pl.total);
        tft.fillRoundRect(wx0,ty-4,max(9,wx1-wx0),9,4,SparkUI::menu().secondary);
        tft.fillCircle(g.timelineX(pl.pos,pl.total),ty,8,SparkUI::menu().text);
    }else{
        ultraText("0 s",g.x0+24,ty,66,SparkUI::menu().secondary,SparkUI::menu().surface);
        ultraText(pl.width==121?"12 s":pl.stepMs==1?"240ms":"24 s",g.x1-24,ty,66,SparkUI::menu().secondary,SparkUI::menu().surface);
    }

    // -2 s | play/pause | +2 s; long press: previous peak | from start | next peak.
    for(int i=0;i<3;i++){
        const int x=box.left(i),y=box.top(),bw=box.step()-9,bx=x+bw/2,by=y+31;
        const bool lit=i==1 && pl.playing;
        tft.fillRoundRect(x,y,bw,63,16,lit?SparkUI::menu().active:SparkUI::menu().surface);
        if(lit){tft.drawRoundRect(x,y,bw,63,16,radioAccent());tft.drawRoundRect(x+1,y+1,bw-2,61,15,radioAccent());}
        if(i!=1){ultraText(i==0?"-2 s":"+2 s",bx,by,bw-8,radioAccent(),SparkUI::menu().surface);continue;}
        if(pl.playing){
            tft.fillRoundRect(bx-12,by-13,8,26,2,radioAccent());
            tft.fillRoundRect(bx+4,by-13,8,26,2,radioAccent());
        }else tft.fillTriangle(bx-10,by-14,bx-10,by+14,bx+14,by,radioAccent());
    }
    ultraPaintNavLabels("< Spitze","Spitze >"); // E2b: written buttons instead of chevrons
}
// Peak = received packet or a level at least 10 dB above the median of its 12 s block.
// Returns the strongest sample of the next run in direction dir, skipping the run under 'from'.
static bool seekPeak(File &f,int width,uint32_t total,uint32_t from,int dir,uint32_t &out){
    Block b;
    uint32_t page=UINT32_MAX;
    int limit=0;
    bool ok=true;
    auto hot=[&](int64_t s,int &raw,int &kind)->bool{
        raw=0;kind=0;
        const uint32_t p=uint32_t(s)/width;
        if(p!=page){
            if(!readBlock(f,p,b)){ok=false;return false;}
            page=p;
            uint8_t sorted[columns];int n=0;
            for(int i=0;i<b.count;i++) if(b.raw[i]) sorted[n++]=b.raw[i];
            if(n){std::nth_element(sorted,sorted+n/2,sorted+n);limit=int(sorted[n/2])-20;}
            else limit=0;
        }
        const int i=int(uint32_t(s)%width);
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
        const int nav=ultraNavHitArrows(x,y);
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
        ultraText(file.c_str(),cx,cy-36,w-70,SparkUI::menu().text,0);
        for(int i=0;i<2;++i){
            const int x=i?cx+6:34;
            tft.fillRoundRect(x,cy+18,cx-40,64,18,SparkUI::menu().surface);
            ultraText(i?"Löschen":"Abbrechen",x+(cx-40)/2,cy+50,cx-46,i?orange:radioAccent(),SparkUI::menu().surface);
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
    UltraViewing viewing;
    File f=SD.open(path,FILE_READ);
    Block block;
    if(!f || f.isDirectory() || !readBlock(f,0,block) || !block.count){
        displayError("Keine Messwerte",true);return;
    }
    View v;
    const size_t stride=block.stride();
    Player pl;pl.width=block.width();pl.stepMs=block.magic[3]==3?1:100;
    v.pages=f.size()/stride;
    const int channel=block.khz(),usb=block.usb;
    if(v.pages>1000000){displayError("Datei zu gross",true);return;}
    v.partial=f.size()%stride || !readBlock(f,v.pages-1,block) || !block.final;
    if(v.partial && v.pages>1 && !readBlock(f,v.pages-1,block))--v.pages;
    Serial.printf("[Tune] player=%d kHz TWR%u\n",channel,unsigned(block.magic[3]));
    pl.total=(v.pages-1)*pl.width+(readBlock(f,v.pages-1,block)?block.count:pl.width);
    Trace trace;
    uint32_t page=UINT32_MAX;
    auto load=[&](uint32_t p)->bool{
        Block b;
        if(!readBlock(f,p,b) || b.width()!=pl.width || b.khz()!=channel || b.usb!=usb ||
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
        if(seekPeak(f,pl.width,pl.total,pl.pos,dir,to)) pl.seek(to,now);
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
                if(ok){displaySuccess("Gelöscht",false);}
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
                const Plot g(pl.width);
                const int64_t to=zone==GraphZone?int64_t(page)*pl.width+g.indexAt(contact.x):g.sampleAt(contact.x,pl.total);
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
                    else pl.seek(int64_t(pl.pos)+dir*int(2000/pl.stepMs),now);
                }
                draw=true;
            }
        }
        if(!down && zone!=NoZone){zone=NoZone;forgetTaps();}

        if(pl.tick(now))draw=true;
        if(pl.playing)previousMillis=now;
        if(pl.pos/pl.width!=page){
            const uint32_t old=page;
            if(!load(pl.pos/pl.width)){
                pl.playing=false;
                pl.seek(pl.pos>old*pl.width?int64_t(old)*pl.width+v.count-1:int64_t(old)*pl.width,now);
                say("Messblock defekt",now);
            }
            draw=true;
        }
        if(note && int32_t(now-noteUntil)>=0){note=nullptr;draw=true;}
        if(busy)draw=true;
        else if(draw){
            paintHistory(trace,channel,usb,v,pl,note);draw=false;
            if(pl.playing!=loggedPlay || (!pl.playing && pl.pos!=loggedPos) || (pl.playing && now-lastLog>=1000)){
                const int at=int(pl.pos%pl.width);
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
