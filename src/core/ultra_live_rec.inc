// E1 (24.12.2026) · Signalmesser OOK: gapless live reception and recording (inside UltraMeter).
// Core 0: Sampler reads the level ~260 000 times per second into a ring of ~8 s (PSRAM).
// Tool task: Live::pump() turns the ring into edges and display columns. The SD card is only used after
// Stop, outside the radio session (Recorded, openMeter). Rules and numbers: ultra_rec.h, MESSWERTE.md.
// Failure: no RAM -> text, no recording. RAM full / low battery -> stops cleanly and saves.
// SD missing -> the recording stays in RAM, «Nochmals speichern». Sampling holes -> pauses, counted.
static volatile int ultraRecCmd=0;            // USB test "nav rec:start|stop|last|<kHz>"
namespace LiveRec {
constexpr uint32_t ringPow2=1u<<20;           // entries of 2 bytes, noise fills ~120 000 per second
constexpr float rxBw=373.6f;                  // best of six filters (MESSWERTE.md §2)
constexpr float fskBw=156.2f,fskAbove=0.092f; // FSK: listens 92 kHz above, the filter edge separates the tones (MESSWERTE-3)
constexpr size_t keepFree=1200*1024;          // PSRAM left for screens and file windows
static void *takeBlock(size_t n){
    if(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)<n+keepFree)return nullptr;
    return heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
}
struct Sampler {
    UltraRec::Ring ring;
    UltraRec::Packer pack;
    TaskHandle_t task=nullptr;
    volatile bool stop=false,done=true;
    volatile uint32_t rateHz=0,fails=0,forced=0;
    volatile uint8_t loudRaw=0;               // levels at or above this (raw <=) may be a signal
    // FF11: while something unknown is recorded, every 20 ms a short look (~0.2 ms, a hole in the recording) at the
    // remembered senders of the Frequenzfinder. Off unless the finder sets it; glanced = index of the one that is heard.
    static constexpr int glanceMost=8;
    volatile bool glance=false;volatile int glanced=-1;
    int glances=0;uint32_t glanceFrf[glanceMost]={},backFrf=0;uint8_t glanceLim[glanceMost]={};
    static uint32_t frfOf(uint32_t hz){return uint32_t((uint64_t(hz)<<25)/32000000ULL);}
    SPIClass *bus=nullptr;int cs=-1,busy=-1;
    static void loop(void *arg){
        Sampler &m=*static_cast<Sampler*>(arg);
        const SPISettings cfg(10000000,MSBFIRST,SPI_MODE0);   // 16 MHz gives 4-5 % wrong levels
        volatile spi_dev_t *dev=*reinterpret_cast<volatile spi_dev_t**>(m.bus->bus());
        const uint32_t csBit=1u<<(m.cs&31),busyBit=1u<<(m.busy&31);
        volatile uint32_t *set=m.cs<32?&GPIO.out_w1ts:&GPIO.out1_w1ts.val,*clr=m.cs<32?&GPIO.out_w1tc:&GPIO.out1_w1tc.val;
        volatile uint32_t *in=m.busy<32?&GPIO.in:&GPIO.in1.val;
        auto claim=[&](){m.bus->beginTransaction(cfg);dev->ms_dlen.ms_data_bitlen=23;};
        claim();
        uint32_t half=getCpuFrequencyMhz()/2;                 // cycles per half µs
        uint32_t last=esp_cpu_get_cycle_count(),rest=0,n=0,quiet=0;
        uint8_t strongest=255;
        int64_t second=esp_timer_get_time(),yielded=second,looked=second;uint32_t secN=0;
        auto ready=[&](){int spin=0;while((*in&busyBit) && ++spin<20000){}return spin<20000;};
        auto hop=[&](uint32_t frf){
            if(!ready())return;
            dev->ms_dlen.ms_data_bitlen=39;*clr=csBit;
            dev->data_buf[0]=0x86u|(frf>>24)<<8|(frf>>16&255)<<16|(frf>>8&255)<<24;dev->data_buf[1]=frf&255;   // SetRfFrequency
            dev->cmd.update=1;while(dev->cmd.update){}
            dev->cmd.usr=1;while(dev->cmd.usr){}
            *set=csBit;dev->ms_dlen.ms_data_bitlen=23;
            const int64_t t0=esp_timer_get_time();while(esp_timer_get_time()-t0<60){}
        };
        auto heard=[&](uint8_t lim){              // 4 of 24 reads, as in lookLevel()
            int k=0;
            for(int i=0;i<24;++i){
                if(!ready())return false;
                *clr=csBit;dev->data_buf[0]=RADIOLIB_SX126X_CMD_GET_RSSI_INST;
                dev->cmd.update=1;while(dev->cmd.update){}
                dev->cmd.usr=1;while(dev->cmd.usr){}
                const uint32_t w=dev->data_buf[0];*set=csBit;
                const uint8_t v=uint8_t(w>>16);k+=((w>>12)&7)==5 && v && v<=lim;
            }
            return k>=4;
        };
        while(!m.stop){
            int spin=0;
            while((*in&busyBit) && ++spin<20000){}
            const uint32_t now=esp_cpu_get_cycle_count();
            uint8_t v=0;
            if(spin<20000){
                *clr=csBit;
                dev->data_buf[0]=RADIOLIB_SX126X_CMD_GET_RSSI_INST;
                dev->cmd.update=1;while(dev->cmd.update){}
                dev->cmd.usr=1;while(dev->cmd.usr){}
                const uint32_t w=dev->data_buf[0];
                *set=csBit;
                if(((w>>12)&7)==5)v=uint8_t(w>>16);           // status: chip mode RX
            }
            const uint32_t d=now-last+rest,t=d/half;rest=d-t*half;last=now;
            if(v){m.pack.add(t,v);if(v<strongest)strongest=v;}
            else {m.fails=m.fails+1;m.pack.add(t,0);}
            if(++n&255)continue;
            const int64_t us=esp_timer_get_time();
            if(m.glance && m.glanced<0 && us-looked>=20000){
                for(int g=0;g<m.glances && m.glanced<0;++g){
                    hop(m.glanceFrf[g]);
                    if(heard(m.glanceLim[g])){int k=1;for(int q=0;q<4;++q)k+=heard(m.glanceLim[g]);if(k>=3)m.glanced=g;}
                }
                hop(m.backFrf);looked=esp_timer_get_time();
            }
            m.pack.loudRaw=m.loudRaw;
            quiet=strongest>m.loudRaw?quiet+1:0;strongest=255;
            // The other tasks of core 0 get 1 ms per 10 s, only while the band is quiet. A signal without
            // any pause is cut after 30 s at the earliest (counted as a hole).
            const bool force=us-yielded>=30000000;
            if(force || (us-yielded>=10000000 && quiet>=4)){
                if(force)m.forced=m.forced+1;
                m.bus->endTransaction();
                vTaskDelay(1);
                claim();
                half=getCpuFrequencyMhz()/2;
                yielded=esp_timer_get_time();quiet=0;
            }
            // N4b: a USB command waits for the SD card. The live picture pauses, a recording is never touched.
            const uint32_t guest=serialBusySince;
            if(guest && !ultraCore0Busy && int32_t(millis()-guest)>30){
                m.bus->endTransaction();
                while(serialBusySince && !m.stop)vTaskDelay(2);
                claim();
                half=getCpuFrequencyMhz()/2;rest=0;last=esp_cpu_get_cycle_count();
                yielded=esp_timer_get_time();quiet=0;
            }
            if(us-second>=1000000){m.rateHz=uint32_t(uint64_t(n-secN)*1000000ULL/uint64_t(us-second));second=us;secN=n;}
        }
        m.bus->endTransaction();
        m.done=true;
        vTaskDelete(nullptr);
    }
    // Watchdog time. (disableCore0WDT floods the log: the idle hook still reports.)
    static void patience(uint32_t ms){
        esp_task_wdt_config_t c={};
        c.timeout_ms=ms;c.idle_core_mask=1;c.trigger_panic=true;   // as in the sdkconfig
        esp_task_wdt_reconfigure(&c);
    }
    bool running() const {return task && !done;}
    bool start(uint16_t *mem){
        if(running())return true;
        bus=meterBus;cs=bruceConfigPins.LoRa_bus.cs;busy=getLoraBusyPin();
        if(!bus || cs<0 || busy<0)return false;
        ring.init(mem,ringPow2);pack=UltraRec::Packer{};pack.r=&ring;
        stop=false;done=false;rateHz=fails=forced=0;loudRaw=0;
        patience(60000);                      // the idle task of core 0 waits longer than 5 s here
        if(xTaskCreatePinnedToCore(loop,"LiveRec",4096,this,4,&task,0)!=pdPASS){
            task=nullptr;done=true;patience(5000);return false;
        }
        return true;
    }
    void halt(){
        if(task && !done){
            stop=true;
            for(int i=0;i<500 && !done;++i)delay(1);
            patience(5000);
            Serial.printf("[LiveRec] stop entries=%lu rate=%lu fails=%lu forced=%lu\n",(unsigned long)ring.head.load(),
                (unsigned long)rateHz,(unsigned long)fails,(unsigned long)forced);
        }
        task=nullptr;
    }
    ~Sampler(){halt();}
};
// Everything that belongs to one recording. Outlives the radio session until it is saved.
struct Live {
    Sampler sam;
    uint16_t *mem=nullptr;
    uint32_t tail=0,overruns=0;
    UltraRec::Slicer cut;
    UltraRec::Edges edges;
    bool recording=false;
    uint8_t col=0;uint64_t colEnd=0;
    int khz=0;tm date{};bool clock=false;
    bool fsk=false;                           // two tones instead of on/off (Tones in ultra_rec.h)
    const char *preset() const {
        return !fsk?"FuriHalSubGhzPresetOok650Async":cut.tones.narrow()?"FuriHalSubGhzPreset2FSKDev238Async":"FuriHalSubGhzPreset2FSKDev476Async";
    }
    const char *why=nullptr;                  // reason for an automatic stop
    Live(){edges.take=takeBlock;}
    // FF17: only the one that took core 0 gives it back. A parked recording of the finder reported «free» when it was
    // deleted, in the middle of the search: the face was painted on core 0 and starved there (watchdog restart).
    bool claimed=false,keep=false;            // keep: the finder owns core 0 for the whole search
    ~Live(){sam.halt();if(claimed)ultraCore0Busy=false;free(mem);}
    bool start(){
        if(sam.running())return true;
        if(!mem)mem=static_cast<uint16_t*>(heap_caps_malloc(size_t(ringPow2)*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        if(!mem)return false;
        tail=0;cut=UltraRec::Slicer{};cut.tones.ring=fsk?&sam.ring:nullptr;col=0;colEnd=0;recording=false;
        return sam.start(mem);
    }
    // column(raw): strongest level of the last 100 ms
    template<class F> void pump(F column){
        const uint32_t head=sam.ring.head.load(std::memory_order_acquire);
        if(head-tail>ringPow2-4096){          // the tool task was away for > 8 s: honest hole
            tail=head-ringPow2/2;++overruns;
            cut.push(1);cut.tones.read=tail;
        }
        while(tail!=head){
            const uint16_t e=mem[tail&(ringPow2-1)];++tail;
            cut.push(e);
            const uint8_t raw=uint8_t(e>>8);
            if(raw && (!col || raw<col))col=raw;
            if(cut.now>=colEnd){column(col);col=0;colEnd=cut.now+200000;}
        }
        if(cut.floorL>=0)sam.loudRaw=uint8_t(255-min(250,cut.floorL+UltraRec::Slicer::onDelta));
    }
    void begin(int k){
        edges.clear();cut.out=&edges;cut.begin(cut.now);
        khz=k;clock=recClock(date);overruns=0;why=nullptr;
        recording=true;claimed=true;ultraCore0Busy=true;
    }
    // Stop: takes what is still in the ring, then the sampler ends (SD and radio share the bus).
    void end(){
        sam.halt();
        pump([](uint8_t){});
        cut.finish();cut.out=nullptr;recording=false;claimed=false;if(!keep)ultraCore0Busy=false;
        Serial.printf("[LiveRec] rec edges=%lu pulses=%lu gaps=%lu gapUs=%llu overrun=%lu span=%llu us full=%d psram=%lu\n",
            (unsigned long)edges.n,(unsigned long)cut.pulses,(unsigned long)cut.gaps,(unsigned long long)cut.gapHalf/2,
            (unsigned long)overruns,(unsigned long long)(cut.now-cut.from)/2,int(cut.failed),
            (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
    // «Letztes Signal sichern»: the same analysis over the ring (last ~8 s).
    void last(int k){
        sam.halt();
        edges.clear();khz=k;clock=recClock(date);overruns=0;why=nullptr;
        cut=UltraRec::Slicer{};cut.out=&edges;cut.begin(0);
        const uint32_t head=sam.ring.head.load(),n=min(head,ringPow2);
        cut.tones.ring=fsk?&sam.ring:nullptr;cut.tones.read=head-n;
        for(uint32_t i=head-n;i!=head;++i)cut.push(mem[i&(ringPow2-1)]);
        cut.finish();cut.out=nullptr;
        Serial.printf("[LiveRec] last edges=%lu pulses=%lu span=%llu us\n",(unsigned long)edges.n,(unsigned long)cut.pulses,
            (unsigned long long)cut.now/2);
    }
};
// ---- saving (after the radio session) ----
struct Saved {
    String original,clean,signal;             // full paths, empty = not written
    String name;                              // recognised protocol or ""
    uint32_t pulses=0,rawPulses=0,gaps=0,bursts=0;uint64_t spanUs=0;
    bool pattern=false;
};
// FF17d: a writer in the background steps aside between two card operations while a hit waits for the radio.
static volatile bool *giveWay=nullptr;static TaskHandle_t giveWayTask=nullptr;
static void stepAside(){
    volatile bool *const hit=giveWay;         // may be cleared meanwhile, the flag itself lives longer than the writer
    if(!hit || xTaskGetCurrentTaskHandle()!=giveWayTask)return;
    for(int i=0;i<8000 && *hit;++i)vTaskDelay(1);
}
// Streams fill(put) into a temporary file, reads it back (CRC), renames. Never overwrites a file.
template<class Fill> static const char *writeFile(const String &dst,Fill fill){
    const String tmp=dst+"tmp";
    stepAside();
    if(SD.exists(dst) || SD.exists(tmp))return "Name belegt";
    stepAside();
    File f=SD.open(tmp,FILE_WRITE);
    if(!f)return "SD Schreibfehler";
    uint32_t crc=0,pause=millis();size_t size=0;
    auto put=[&](const void *p,size_t n){
        crc=UltraOok::crc32(static_cast<const uint8_t*>(p),n,crc);size+=n;
        if(millis()-pause>200){delay(2);pause=millis();}
        stepAside();
        return f.write(static_cast<const uint8_t*>(p),n)==n;
    };
    bool ok=fill(put);
    stepAside();
    f.close();
    stepAside();
    uint8_t *buf=static_cast<uint8_t*>(malloc(4096));
    File back=ok && buf?SD.open(tmp,FILE_READ):File();
    ok=back && back.size()==size;
    uint32_t check=0,rest=millis();
    for(size_t i=0;ok && i<size;){
        stepAside();
        const size_t k=min<size_t>(4096,size-i);
        ok=back.read(buf,k)==k;check=UltraOok::crc32(buf,k,check);i+=k;
        if(millis()-rest>200){delay(2);rest=millis();}      // idle task watchdog (large files)
    }
    if(back)back.close();
    free(buf);
    stepAside();
    ok=ok && check==crc && SD.rename(tmp,dst);
    if(!ok){SD.remove(tmp);return "SD Schreibfehler";}
    Serial.printf("[LiveRec] saved %s bytes=%u crc=%08lX verified=1\n",dst.c_str(),unsigned(size),(unsigned long)crc);
    return nullptr;
}
template<class Src> static const char *writeSub(const String &dst,uint32_t hz,const char *preset,Src src){
    return writeFile(dst,[&](auto put){
        using W=UltraRec::SubWriter<decltype(put)>;
        void *m=malloc(sizeof(W));
        if(!m)return false;
        W *w=new(m) W(put);
        w->head(hz,preset);
        src([&](bool on,uint64_t us){w->seg(on,us);});
        const bool ok=w->end();
        w->~W();free(m);
        return ok;
    });
}
// Bursts = parts separated by >= 300 ms of silence. which = index, returns the number of bursts.
template<class F> static uint32_t burst(const UltraRec::Clean &c,const UltraRec::Edges &e,uint32_t which,F f){
    uint32_t k=0;bool any=false;
    c.run(e,[&](bool on,uint64_t us){
        if(!on && us>=300000){if(any){++k;any=false;}return;}
        if(on)any=true;
        if(k==which && any)f(on,us);
    });
    return k+(any?1:0);
}
static uint32_t bestBurst(const UltraRec::Clean &c,const UltraRec::Edges &e,uint32_t &count){
    uint32_t best=0,most=0,k=0,n=0;
    c.run(e,[&](bool on,uint64_t us){
        if(on){++n;return;}
        if(us>=300000 && n){if(n>most){most=n;best=k;}++k;n=0;}
    });
    if(n){if(n>most)best=k;++k;}
    count=k;
    return best;
}
// Name only: the file keeps the measured (averaged) times. Generating it anew from the name would turn a
// wrong guess into a wrong signal.
static String recognise(const UltraRec::Clean &c,const UltraRec::Edges &e,uint32_t hz,const char *preset,uint32_t part){
    std::vector<int> v;
    v.reserve(1200);
    burst(c,e,part,[&](bool on,uint64_t us){
        if(v.size()>=1200 || (v.empty() && !on))return;
        const int d=int(min<uint64_t>(us,900000));
        v.push_back(on?d:-d);
    });
    if(v.size()<16)return "";
    if(v.back()>0)v.push_back(-20000);         // the frame ends with silence
    RfCodes code;
    if(!rf_protocol_decode_capture(v,hz,preset,code))return "";
    return code.protocol=="RAW"?String(""):code.protocol;
}
// place != 0 (Frequenzfinder): /SubGHz/Frequenzfinder/<day>/<MHz>/<MHz>_<HHMM>.sub, several signals in one folder, no raw levels.
static const char *save(Live &l,UltraRec::Clean &c,Saved &o,bool brief,int place=0){
    if(!l.cut.pulses)return "Kein Signal";
    if(!setupSdCard())return "SD fehlt";
    if(SD.totalBytes()<=SD.usedBytes()+uint64_t(l.edges.n)*16+uint64_t(ringPow2)*2+65536ULL)return "SD voll";
    const uint32_t hz=uint32_t(l.khz)*1000;
    char folder[64],base[96];
    if(const char *e=recFolder(folder,sizeof(folder),l.date,l.clock,place?finderRoot:"/SubGHz/Aufnahmen"))return e;
    static const char *const exts[]={".sub","_ohne.sub","_signal.sub",".raws"};
    if(const char *e=recBase(base,sizeof(base),folder,l.khz,l.date,l.clock,exts,4,place))return e;
    const uint32_t t0=millis();
    o=Saved{};o.rawPulses=l.cut.pulses;o.gaps=l.cut.gaps+l.overruns;o.spanUs=(l.cut.now-l.cut.from)/2;
    if(const char *e=writeSub(String(base)+".sub",hz,l.preset(),[&](auto f){UltraRec::original(l.edges,f);}))return e;
    o.original=String(base)+".sub";
    if(c.learn(l.edges,l.cut.floorDbm())){
        const uint32_t part=bestBurst(c,l.edges,o.bursts);
        o.pulses=c.pulses;o.pattern=c.pattern;
        if(!writeSub(String(base)+"_ohne.sub",hz,l.preset(),[&](auto f){c.run(l.edges,f);}))o.clean=String(base)+"_ohne.sub";
        if(!brief)o.name=recognise(c,l.edges,hz,l.preset(),part);
    }
    // Raw levels of the last ~8 s: "LRAW", version, header size, Hz, entries, then raw<<8|half µs, oldest first.
    const uint32_t head=l.sam.ring.head.load(),n=min(head,ringPow2);
    if(!brief && !place)writeFile(String(base)+".raws",[&](auto put){
        uint8_t h[20]={'L','R','A','W'};
        UltraOok::put16(h+4,1);UltraOok::put16(h+6,sizeof(h));UltraOok::put32(h+8,hz);UltraOok::put32(h+12,n);UltraOok::put32(h+16,l.fsk?1562:3736);
        if(!put(h,sizeof(h)))return false;
        for(uint32_t i=head-n;i!=head;){
            const uint32_t at=i&(ringPow2-1),k=min<uint32_t>(min<uint32_t>(4096,head-i),ringPow2-at);
            if(!put(l.mem+at,size_t(k)*2))return false;
            i+=k;
        }
        return true;
    });
    if(l.fsk)Serial.printf("[LiveRec] fsk on=%llu split=%llu us sep=%.1f dB %s\n",(unsigned long long)l.cut.tones.onHalf/2,
        (unsigned long long)l.cut.tones.splitHalf/2,l.cut.tones.splitHalf?l.cut.tones.sepSum/2.0/l.cut.tones.splitHalf:0.0,l.preset());
    Serial.printf("[LiveRec] clean=%lu dropped=%lu pattern=%d bursts=%lu name=%s floor=%d top=%d saveMs=%lu\n",(unsigned long)c.pulses,
        (unsigned long)c.dropped,int(c.pattern),(unsigned long)o.bursts,o.name.length()?o.name.c_str():"-",l.cut.floorDbm(),-c.top,
        (unsigned long)(millis()-t0));
    return nullptr;
}
static Live *finished=nullptr;                // set by measure() for openMeter()
} // namespace LiveRec
static void recUsb(const String &s){
    ultraRecCmd=s=="start"?1:s=="stop"?2:s=="last"?3:s=="ook"?4:s=="fsk"?5:s.toInt();
    Serial.printf("[LiveRec] cmd=%d\n",int(ultraRecCmd));
}
