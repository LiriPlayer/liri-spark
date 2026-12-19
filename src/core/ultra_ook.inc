// liri9 · Sub-GHz → Signalmesser → Suchlauf → Impulse. Inside UltraMeter, receive only.
// Fixed frequency, internal antenna, existing GFSK profile (156.2 kHz). No profile switch,
// no sweep, no SD, drawing or serial output inside the timed loop. Nothing is transmitted.
static SPIClass *meterBus=nullptr;   // set by withRadio for the direct RSSI path
static bool ultraOokSlow=false;      // diagnostic fallback: read RSSI through RadioLib
namespace Pulse {
constexpr uint32_t windowUs=2000000, maxSamples=300000, minSamples=37500, maxSegs=4096;
// One PSRAM block for samples, segments and the analysis. Freed when the panel closes.
struct Store {
    void *block=nullptr;
    uint32_t *t=nullptr;uint8_t *raw=nullptr;
    UltraOok::Result *res=nullptr;
    uint32_t cap=0;
    bool alloc(){
        for(uint32_t c=maxSamples;c>=minSamples;c/=2){
            const size_t bytes=sizeof(UltraOok::Result)+maxSegs*sizeof(UltraOok::Seg)+c*5+16;
            block=heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
            if(!block)continue;
            uint8_t *p=static_cast<uint8_t*>(block);
            res=reinterpret_cast<UltraOok::Result*>(p);memset(res,0,sizeof(*res));
            p+=(sizeof(UltraOok::Result)+3)&~size_t(3);
            res->seg=reinterpret_cast<UltraOok::Seg*>(p);res->cap=maxSegs;p+=maxSegs*sizeof(UltraOok::Seg);
            t=reinterpret_cast<uint32_t*>(p);p+=c*4;
            raw=p;cap=c;
            return true;
        }
        return false;
    }
    ~Store(){free(block);}
};
struct Run {
    uint32_t n=0,windowUs=0,number=0;
    bool overflow=false,aborted=false,slow=false,have=false,saved=false;
    UltraOok::Decode dec;
};
// Timed loop. BUSY is polled before every read; a timeout or a chip outside RX stores raw=0.
static void capture(Module &mod,Store &st,Run &run){
    const int cs=bruceConfigPins.LoRa_bus.cs,busy=getLoraBusyPin();
    SPIClass *bus=meterBus;
    const bool slow=run.slow || !bus;
    const SPISettings fast(8000000,MSBFIRST,SPI_MODE0);
    uint8_t tx[3]={RADIOLIB_SX126X_CMD_GET_RSSI_INST,0,0},rx[3];
    feedLoopWDT();
    const int64_t t0=esp_timer_get_time();
    uint32_t n=0,now=0;
    run.overflow=run.aborted=false;
    for(;;){
        now=uint32_t(esp_timer_get_time()-t0);
        if(now>=windowUs)break;
        if(n==st.cap){run.overflow=true;break;}
        if(!(n&1023) && (ultraStopping() || EscPress || returnToMenu)){run.aborted=true;break;}
        uint8_t v=0;
        if(slow){
            if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&v,1)!=RADIOLIB_ERR_NONE)v=0;
        }else{
            int spin=0;
            while(gpio_get_level(gpio_num_t(busy)) && ++spin<4000){}
            if(spin<4000){
                bus->beginTransaction(fast);
                gpio_set_level(gpio_num_t(cs),0);
                bus->transferBytes(tx,rx,3);
                gpio_set_level(gpio_num_t(cs),1);
                bus->endTransaction();
                if(((rx[1]>>4)&7)==5)v=rx[2];   // status: chip mode RX
            }
        }
        st.t[n]=now;st.raw[n]=v;++n;
    }
    feedLoopWDT();
    run.n=n;run.windowUs=now<windowUs?now:windowUs;
}
static void report(const Store &st,const Run &run){
    const auto &r=*st.res;const auto &tm=r.tm;const auto &d=run.dec;
    Serial.printf("[OOK] run=%lu path=%s n=%lu ms=%lu rate=%lu p50=%lu p95=%lu p99=%lu p999=%lu max=%lu at=%lu err=%lu ovf=%d abort=%d gaps=%lu gapUs=%lu minSeg=%lu\n",
        (unsigned long)run.number,run.slow?"radiolib":"direct",(unsigned long)run.n,(unsigned long)(run.windowUs/1000),
        (unsigned long)tm.rateHz,(unsigned long)tm.p50,(unsigned long)tm.p95,(unsigned long)tm.p99,(unsigned long)tm.p999,
        (unsigned long)tm.maxDt,(unsigned long)tm.maxAt,(unsigned long)tm.errors,int(run.overflow),int(run.aborted),
        (unsigned long)tm.gaps,(unsigned long)tm.gapUs,(unsigned long)tm.minSegUs);
    Serial.printf("[OOK] floor=%d noise=%d on=%d off=%d segs=%lu full=%d pulses=%lu msgs=%lu complete=%lu glitches=%lu decode=%s frames=%u bad=%u data=%02X%02X%02X%02X\n",
        UltraOok::dbmTenths(r.lv.floorMedian)/10,r.lv.noise,r.lv.onDelta,r.lv.offDelta,(unsigned long)r.count,int(r.full),
        (unsigned long)r.pulses,(unsigned long)r.groups,(unsigned long)r.complete,(unsigned long)r.glitches,
        UltraOok::whyText(d.why),unsigned(d.frames),unsigned(d.bad),d.data[0],d.data[1],d.data[2],d.data[3]);
    // Interval histogram (µs:count, non-empty bins) for the PC replay of the real timing.
    char line[200];int len=0;
    for(int i=0;i<UltraOok::histBins;i++){
        if(!tm.hist[i])continue;
        len+=snprintf(line+len,sizeof(line)-len," %d:%lu",i,(unsigned long)tm.hist[i]);
        if(len>150){Serial.printf("[OOK] dt%s\n",line);len=0;}
    }
    if(len)Serial.printf("[OOK] dt%s\n",line);
    // Up to 12 largest gaps with their position.
    for(int k=0,shown=0;k<int(r.count) && shown<12;k++)
        if(r.seg[k].state==UltraOok::Gap){
            Serial.printf("[OOK] gap at=%lu us=%lu\n",(unsigned long)r.seg[k].start,(unsigned long)r.seg[k].dur);++shown;
        }
}
// Temporary file, full read-back and byte compare, then rename. Never overwrites a file.
static const char *save(const Store &st,const Run &run,int khz,char *name,size_t room){
    using namespace UltraOok;
    if(!sdcardMounted)return "Nur RAM: SD fehlt";
    Meta m;m.freqHz=uint32_t(khz)*1000;m.antenna=0;
    m.flags=uint16_t((run.overflow?1:0)|(run.aborted?2:0));
    const uint32_t size=fileSize(*st.res);
    uint8_t *buf=static_cast<uint8_t*>(heap_caps_malloc(size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!buf)return "Kein RAM frei";
    struct Free {uint8_t *p;~Free(){free(p);}} release{buf};
    Parsed check;
    if(encode(*st.res,run.dec,m,buf)!=size || parse(buf,size,check)!=FileOk)return "Formatfehler";
    if(SD.totalBytes()<=SD.usedBytes()+size+65536ULL)return "SD voll";
    if(!makeFolder("/SubGHz") || !makeFolder("/SubGHz/OOK"))return "SD Ordner fehlt";
    char path[48]={},tmp[48]={};
    for(int i=1;i<10000 && !path[0];i++){
        snprintf(tmp,sizeof(tmp),"/SubGHz/OOK/%s_%04d.ook",MHz(khz,'.').text,i);
        char part[48];snprintf(part,sizeof(part),"/SubGHz/OOK/%s_%04d.tmp",MHz(khz,'.').text,i);
        if(!SD.exists(tmp) && !SD.exists(part)){memcpy(path,tmp,sizeof(path));memcpy(tmp,part,sizeof(tmp));}
    }
    if(!path[0])return "SD voll";
    File f=SD.open(tmp,FILE_WRITE);
    bool ok=f && f.write(buf,size)==size;
    if(f)f.close();
    File back=SD.open(tmp,FILE_READ);
    ok=ok && back && back.size()==size;
    uint8_t chunk[256];
    for(uint32_t i=0;ok && i<size;i+=sizeof(chunk)){
        const uint32_t k=size-i<sizeof(chunk)?size-i:sizeof(chunk);
        ok=back.read(chunk,k)==k && !memcmp(chunk,buf+i,k);
    }
    if(back)back.close();
    if(!ok || ultraStopping() || SD.exists(path) || !SD.rename(tmp,path)){
        SD.remove(tmp);
        Serial.printf("[OOK] save failed %s\n",path);
        return "SD Schreibfehler";
    }
    // Read the final file again, parse it and compare it with the sequence still in RAM.
    File done=SD.open(path,FILE_READ);
    ok=done && done.size()==size && done.read(buf,size)==size;
    if(done)done.close();
    Parsed o;
    const uint32_t want=st.res->count<maxFileSegs?st.res->count:maxFileSegs;
    ok=ok && parse(buf,size,o)==FileOk && o.count==want && o.meta.freqHz==m.freqHz &&
       o.dec.status==run.dec.status && !memcmp(o.dec.data,run.dec.data,4);
    for(uint32_t i=0;ok && i<o.count;i++){
        const uint8_t *s=o.segs+8*i;const Seg &q=st.res->seg[i];
        ok=get32(s)==q.dur && s[4]==q.state && s[5]==q.flags;
    }
    if(!ok){Serial.printf("[OOK] verify failed %s\n",path);return "SD prüfen";}
    Serial.printf("[OOK] saved %s bytes=%lu crc=%08lX verified=1\n",path,(unsigned long)size,(unsigned long)get32(buf+size-4));
    snprintf(name,room,"%s",strrchr(path,'/')+1);
    return nullptr;
}
static void msText(char *buf,size_t n,const char *pre,uint32_t us,const char *post){
    snprintf(buf,n,"%s%lu,%02lu ms%s",pre,(unsigned long)(us/1000),(unsigned long)((us%1000+5)/10>99?99:(us%1000+5)/10),post);
}
static int screen(const TuneGrid &g,int khz,const Store &st,const Run &run,const char *note,bool noteOk){
    char buf[64];
    if(g.draw)tft.fillScreen(0);
    snprintf(buf,sizeof(buf),"Impulse   %s MHz",MHz(khz).text);
    g.text(-1,buf,mint);
    if(!run.have){
        g.text(0,"GFSK 156 kHz, Intern",muted);
        if(g.button(3,0,1,ultraOokSlow?"Messweg RadioLib":"Messweg direkt"))return 2;
        g.text(1,"2 s messen, nur Empfang",muted);
        if(!note)g.text(2,"Eigenen Sender jetzt auslösen",muted);
        if(note)g.text(2,note,noteOk?mint:orange);
        if(g.button(4,0,1,"Messen",true))return 0;
    }else{
        const auto &r=*st.res;const auto &tm=r.tm;
        snprintf(buf,sizeof(buf),"%lu,%lu k/s   ",(unsigned long)(tm.rateHz/1000),(unsigned long)(tm.rateHz%1000/100));
        char gap[32];msText(gap,sizeof(gap),"Lücke ",tm.maxDt,"");
        strncat(buf,gap,sizeof(buf)-strlen(buf)-1);
        g.text(0,buf,muted);
        msText(buf,sizeof(buf),"",tm.minSegUs,"");
        char line[64];snprintf(line,sizeof(line),"%lu Impulse   ab %s",(unsigned long)r.pulses,buf);
        g.text(1,line,white);
        const auto &d=run.dec;
        if(d.status==UltraOok::DecOk)snprintf(line,sizeof(line),"LSO1 %02X %02X %02X  x%u",d.data[0],d.data[1],d.data[2],unsigned(d.frames));
        else if(!r.pulses)snprintf(line,sizeof(line),"Kein Impuls erkannt");
        else snprintf(line,sizeof(line),"Unklar: %s",UltraOok::whyText(d.why));
        g.text(2,line,d.status==UltraOok::DecOk?mint:orange);
        if(note)g.text(3,note,noteOk?mint:orange);
        else if(tm.errors || tm.gaps || run.overflow || run.aborted){
            snprintf(line,sizeof(line),"%s%lu Fehler  %lu Lücken",run.aborted?"Abbruch  ":run.overflow?"Voll  ":"",
                     (unsigned long)tm.errors,(unsigned long)tm.gaps);
            g.text(3,line,orange);
        }
        if(g.button(4,0,2,"Neu",true))return 0;
        if(g.button(4,1,2,run.saved?"Gespeichert":"Speichern",!run.saved))return 1;
    }
    if(g.button(5,0,1,"Zurück"))return 99;
    return -1;
}
// Returns an error text or nullptr. usb is forced back to the internal antenna.
static const char *panel(Module &mod,SX1262 &radio,int khz,bool &usb){
    if(usb){
        if(radio.standby()!=RADIOLIB_ERR_NONE || !ultraSelectAntenna(false))return "Antennenfehler";
        usb=false;
    }
    if(radio.standby()!=RADIOLIB_ERR_NONE)return "Funkfehler";
    ConfigFSK_t cfg;
    cfg.frequency=khz/1000.0f;cfg.bitRate=4.8f;cfg.frequencyDeviation=5.0f;
    cfg.receiverBandwidth=156.2f;cfg.preambleLength=16;cfg.power=-9;
    if(radio.beginFSK(cfg)!=RADIOLIB_ERR_NONE)return "Profilfehler";
    if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Empfangsfehler";
    Serial.printf("[OOK] panel kHz=%d modem=GFSK bw=156.2 antenna=intern\n",khz);
    Store st;
    Run run;
    static uint32_t runs=0;
    const char *note=nullptr;bool noteOk=false,dirty=true;
    char saved[40]={};
    uint32_t lastInput=millis();
    while(!ultraStopping() && !returnToMenu && millis()-lastInput<duration){
        TuneInput key=meterInput();
        if(key.back)break;
        if(ultraOverlayBusy()){dirty=true;delay(12);continue;}
        const TuneGrid draw{int(tftWidth)-68,(int(tftHeight)-80)/6,{},true};
        if(dirty){GuitionCanvasGuard frame;screen(draw,khz,st,run,note,noteOk);dirty=false;}
        if(!key.tap){delay(12);continue;}
        const int action=screen({int(tftWidth)-68,(int(tftHeight)-80)/6,key,false},khz,st,run,note,noteOk);
        lastInput=millis();
        if(action==99)break;
        if(action==0){
            if(!st.block && !st.alloc()){note="Kein RAM frei";noteOk=false;dirty=true;continue;}
            run=Run{};run.number=++runs;run.slow=ultraOokSlow;note=nullptr;
            {
                GuitionCanvasGuard frame;
                tft.fillScreen(0);
                draw.text(1,"Messung 2 s ...",mint);
                draw.text(2,"Bitte nicht bedienen",muted);
            }
            ultraToolStatus("Impulse");
            capture(mod,st,run);
            if(run.aborted && EscPress){meterInput();}
            UltraOok::detect(st.t,st.raw,run.n,run.windowUs,*st.res);
            run.dec=UltraOok::decode(*st.res);
            run.have=true;
            report(st,run);
            ultraToolStatus(MHz(khz).text);
            forgetTaps();
        }else if(action==2){
            ultraOokSlow=!ultraOokSlow;
            Serial.printf("[OOK] path=%s\n",ultraOokSlow?"radiolib":"direct");
        }else if(action==1 && run.have && !run.saved){
            note=save(st,run,khz,saved,sizeof(saved));
            run.saved=!note;noteOk=!note;
            if(!note)note=saved;
        }
        dirty=true;
    }
    if(radio.standby()!=RADIOLIB_ERR_NONE)return "Funkfehler";
    return nullptr;
}
} // namespace Pulse
