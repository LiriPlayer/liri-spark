// liri23 · Signalmesser → Modus «OOK» (inside UltraMeter, after Pulse). A sampler task on core 0
// reads GetRssiInst without pause (~62 k/s) into a PSRAM ring; the tool task draws 10x per second
// and, while «Aufnahme» runs, saves every signal as .ook + sendable .sub (Pulse::save). Receive only.
#include "ultra_live_ook.h"
namespace LiveOok {
constexpr uint32_t ringPow2=1u<<19;          // 524 288 samples = ~8.4 s at 62 k/s (2.6 MB PSRAM)
constexpr uint32_t maxEventUs=3500000;       // UltraOok::detect handles up to 5.12 s incl. pre-run
struct Sampler {
    UltraLiveOok::Stream s;
    void *block=nullptr;
    TaskHandle_t task=nullptr;
    volatile bool stop=false,done=true;
    volatile uint32_t rateHz=0,fails=0;
    SPIClass *bus=nullptr;int cs=-1,busy=-1;
    bool alloc(){
        if(block)return true;
        block=heap_caps_malloc(size_t(ringPow2)*5,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        return block!=nullptr;
    }
    static void loop(void *arg){
        Sampler &m=*static_cast<Sampler*>(arg);
        const SPISettings fast(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0);
        uint8_t tx[3]={RADIOLIB_SX126X_CMD_GET_RSSI_INST,0,0},rx[3];
        const int64_t t0=esp_timer_get_time();
        uint32_t secStart=0,secCount=0,lastYield=0;
        while(!m.stop){
            uint32_t now=uint32_t(esp_timer_get_time()-t0);
            // Priority 3 keeps the input task (2) on core 1. IDLE0 and the serial guard get 1 ms
            // once per second outside a signal (in a signal at the latest after 4.6 s: events end by 3.5 s, TWDT is 5 s).
            if(now-lastYield>=(m.s.active?4600000u:1000000u)){
                vTaskDelay(1);lastYield=now=uint32_t(esp_timer_get_time()-t0);
            }
            uint8_t v=0;int spin=0;
            while(gpio_get_level(gpio_num_t(m.busy)) && ++spin<4000){}
            if(spin<4000){
                m.bus->beginTransaction(fast);
                gpio_set_level(gpio_num_t(m.cs),0);
                m.bus->transferBytes(tx,rx,3);
                gpio_set_level(gpio_num_t(m.cs),1);
                m.bus->endTransaction();
                if(((rx[1]>>4)&7)==5)v=rx[2];   // status: chip mode RX
            }
            if(!v)m.fails=m.fails+1;
            m.s.push(now,v);
            ++secCount;
            if(now-secStart>=1000000){m.rateHz=uint32_t(uint64_t(secCount)*1000000ULL/(now-secStart));secStart=now;secCount=0;}
        }
        m.done=true;
        vTaskDelete(nullptr);
    }
    bool start(){
        if(task && !done)return true;
        bus=meterBus;cs=bruceConfigPins.LoRa_bus.cs;busy=getLoraBusyPin();
        if(!bus || cs<0 || busy<0 || !alloc())return false;
        uint32_t *t=static_cast<uint32_t*>(block);
        s.init(t,reinterpret_cast<uint8_t*>(t+ringPow2),ringPow2,maxEventUs);
        stop=false;done=false;rateHz=0;fails=0;
        if(xTaskCreatePinnedToCore(loop,"LiveOOK",4096,this,3,&task,0)!=pdPASS){
            task=nullptr;done=true;return false;
        }
        Serial.printf("[LiveOOK] start ring=%lu maxUs=%lu\n",(unsigned long)ringPow2,(unsigned long)maxEventUs);
        return true;
    }
    void halt(){
        if(task && !done){
            stop=true;
            for(int i=0;i<200 && !done;++i)delay(1);
            Serial.printf("[LiveOOK] stop samples=%lu events=%lu fails=%lu colDrop=%lu evDrop=%lu\n",
                (unsigned long)s.seq.load(),(unsigned long)s.eventsMade,(unsigned long)fails,
                (unsigned long)s.cols.dropped,(unsigned long)s.events.dropped);
        }
        task=nullptr;
    }
    bool running() const {return task && !done;}
    ~Sampler(){halt();free(block);}
};
// Analyse one event and, when saving is on, write .ook + .sub. name receives the screen text.
static const char *handle(Sampler &m,const UltraLiveOok::Event &e,Pulse::Store &st,int khz,bool saving,
                          char *name,size_t room,uint32_t &pulses){
    pulses=0;
    if(!st.block && !st.alloc())return "Kein RAM frei";
    Pulse::Run run;
    run.n=m.s.copy(e,st.t,st.raw,st.cap,run.windowUs);
    if(!run.n)return "Puffer überholt";
    run.triggered=true;run.overflow=e.cut;
    UltraOok::detect(st.t,st.raw,run.n,run.windowUs,*st.res);
    run.dec=UltraOok::decode(*st.res);
    run.have=true;
    pulses=st.res->pulses;
    Serial.printf("[LiveOOK] event n=%lu ms=%lu cut=%d floor=%d thr=%d pulses=%lu\n",(unsigned long)run.n,
        (unsigned long)(run.windowUs/1000),int(e.cut),UltraOok::dbmTenths(e.floorL)/10,UltraOok::dbmTenths(e.thr)/10,
        (unsigned long)pulses);
    Pulse::report(st,run);
    // Background noise also crosses the threshold (cut events, many glitches): not saved.
    const auto &r=*st.res;
    if(!r.complete && (r.pulses<8 || r.glitches>=r.pulses))return saving?"Rauschen, nicht gesp.":"Rauschen";
    if(!saving){snprintf(name,room,"Signal %lu Imp.",(unsigned long)pulses);return nullptr;}
    Pulse::lastSub[0]=0;
    return Pulse::save(st,run,khz,name,room);
}
} // namespace LiveOok
