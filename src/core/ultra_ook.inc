// liri9 · Sub-GHz → Signalmesser → Suchlauf → Impulse. Inside UltraMeter, receive only.
// Fixed frequency, internal antenna, existing GFSK profile (156.2 kHz). No profile switch,
// no sweep, no SD, drawing or serial output inside the timed loop. Nothing is transmitted.
static SPIClass *meterBus=nullptr;   // set by withRadio for the direct RSSI path
static bool ultraOokSlow=false;      // diagnostic fallback: read RSSI through RadioLib
namespace Pulse {
constexpr uint32_t windowUs=60000000, maxSamples=400000, minSamples=37500, maxSegs=65535;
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
    bool timeout=false,triggered=false;   // liri18-trig
    uint32_t waitedMs=0;
    UltraOok::Decode dec;
};
// Timed loop. BUSY is polled before every read; a timeout or a chip outside RX stores raw=0.
static void capture(Module &mod,Store &st,Run &run){
    const int cs=bruceConfigPins.LoRa_bus.cs,busy=getLoraBusyPin();
    SPIClass *bus=meterBus;
    const bool slow=run.slow || !bus;
    const SPISettings fast(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0);
    uint8_t tx[3]={RADIOLIB_SX126X_CMD_GET_RSSI_INST,0,0},rx[3];
    feedLoopWDT();
    const UBaseType_t prio=uxTaskPriorityGet(nullptr);
    if(prio<2)vTaskPrioritySet(nullptr,2);
    Serial.printf("[OOK] task prio=%u->%u core=%d\n",unsigned(prio),unsigned(uxTaskPriorityGet(nullptr)),xPortGetCoreID());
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
    if(prio<2)vTaskPrioritySet(nullptr,prio);
    feedLoopWDT();
    run.n=n;run.windowUs=now<windowUs?now:windowUs;
}
// liri18-trig · «Auf Impuls»: same direct read as capture(), into a ring buffer until a pulse
// (UltraOokTrig) plus 2 s, at most 60 min. Back/stop aborts. Nothing is drawn while it runs.
static void captureWait(Module &mod,Store &st,Run &run,uint32_t limitUs){
    const int cs=bruceConfigPins.LoRa_bus.cs,busy=getLoraBusyPin();
    SPIClass *bus=meterBus;
    const bool slow=run.slow || !bus;
    const SPISettings fast(ULTRA_RADIO_SPI_HZ,MSBFIRST,SPI_MODE0);
    uint8_t tx[3]={RADIOLIB_SX126X_CMD_GET_RSSI_INST,0,0},rx[3];
    static UltraOokTrig::Ring ring;
    ring.init(st.t,st.raw,st.cap);
    feedLoopWDT();
    const UBaseType_t prio=uxTaskPriorityGet(nullptr);
    if(prio<2)vTaskPrioritySet(nullptr,2);
    Serial.printf("[OOK] wait start cap=%lu limit=%lus\n",(unsigned long)st.cap,(unsigned long)(limitUs/1000000));
    const int64_t t0=esp_timer_get_time();
    uint32_t now=0,count=0;
    bool done=false;
    run.overflow=run.aborted=run.timeout=false;
    while(!done){
        now=uint32_t(esp_timer_get_time()-t0);
        if(!ring.fired && now>=limitUs){run.timeout=true;break;}
        if(!(++count&1023) && (ultraStopping() || EscPress || returnToMenu)){run.aborted=true;break;}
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
                if(((rx[1]>>4)&7)==5)v=rx[2];
            }
        }
        done=ring.push(now,v);
    }
    if(prio<2)vTaskPrioritySet(nullptr,prio);
    feedLoopWDT();
    run.overflow=ring.overflow;
    run.waitedMs=ring.fired?ring.trigT/1000:0;
    const uint32_t trigAbs=ring.trigT;
    run.n=ring.linearize(run.windowUs);
    run.triggered=ring.fired;
    Serial.printf("[OOK] wait %s at=%lums floor=%d thr=%d n=%lu win=%lums pre=%lums ovf=%d\n",
        ring.fired?"trigger":run.aborted?"abort":"timeout",(unsigned long)(ring.fired?trigAbs/1000:now/1000),
        UltraOok::dbmTenths(ring.floorL)/10,UltraOok::dbmTenths(ring.thr)/10,(unsigned long)run.n,
        (unsigned long)(run.windowUs/1000),(unsigned long)(ring.trigT/1000),int(run.overflow));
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
// Temporary file, full read-back compare, then rename. Never overwrites a file.
static bool writeChecked(const char *dst,const char *tmp,const uint8_t *buf,size_t size){
    if(SD.exists(dst) || SD.exists(tmp))return false;
    File f=SD.open(tmp,FILE_WRITE);
    bool ok=f && f.write(buf,size)==size;
    if(f)f.close();
    File back=SD.open(tmp,FILE_READ);
    ok=ok && back && back.size()==size;
    uint8_t chunk[256];
    for(size_t i=0;ok && i<size;i+=sizeof(chunk)){
        const size_t k=size-i<sizeof(chunk)?size-i:sizeof(chunk);
        ok=back.read(chunk,k)==k && !memcmp(chunk,buf+i,k);
    }
    if(back)back.close();
    if(!ok || ultraStopping() || SD.exists(dst) || !SD.rename(tmp,dst)){SD.remove(tmp);return false;}
    return true;
}
// liri22: .sub text from the analysed pulses. Same checks as Datei öffnen → Senden (inspect, and
// build only for the log: outside 868.05–868.55 MHz the file is still kept for other devices).
struct SubText {
    char *txt=nullptr;int32_t *seg=nullptr;size_t len=0;
    UltraOokSub::Info info;const char *sendable=nullptr;
    ~SubText(){free(txt);free(seg);}
};
static const char *makeSub(const Store &st,int khz,SubText &o){
    const uint32_t n=st.res->count;
    const size_t cap=UltraOokSub::room(n);
    o.txt=static_cast<char*>(heap_caps_malloc(cap,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    o.seg=static_cast<int32_t*>(heap_caps_malloc((n+1)*sizeof(int32_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!o.txt || !o.seg)return "Kein RAM frei";
    if(const char *e=UltraOokSub::convert(st.res->seg,n,uint32_t(khz)*1000,o.txt,cap,o.info))return e;
    ::UltraSub::Summary meta;
    if(const char *e=::UltraSub::inspect(reinterpret_cast<const uint8_t*>(o.txt),o.info.len,meta))return e;
    ::UltraSubRaw::Plan plan;plan.seg=o.seg;plan.cap=n+1;
    o.sendable=::UltraSubRaw::build(reinterpret_cast<const uint8_t*>(o.txt),o.info.len,meta,plan);
    o.len=o.info.len;
    return nullptr;
}
static char lastSub[112]={};   // liri23: full path of the last .sub written by save()
// liri22: saves "<MHz>_<HHMM>.ook" and, with complete pulses, the sendable ".sub" with the same
// name into /SubGHz/Aufnahmen/<NNN TT.MM>/. name gets the base name for the screen.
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
    SubText sub;
    const char *subErr=makeSub(st,khz,sub);
    if(SD.totalBytes()<=SD.usedBytes()+size+sub.len+65536ULL)return "SD voll";
    tm date;
    const bool clock=recClock(date);
    char folder[64],base[96];
    if(const char *e=recFolder(folder,sizeof(folder),date,clock))return e;
    static const char *const exts[]={".ook",".sub"};
    if(const char *e=recBase(base,sizeof(base),folder,khz,date,clock,exts,2))return e;
    char path[112],tmp[112];
    snprintf(path,sizeof(path),"%s.ook",base);snprintf(tmp,sizeof(tmp),"%s.ooktmp",base);
    if(!writeChecked(path,tmp,buf,size)){
        Serial.printf("[OOK] save failed %s\n",path);
        return "SD Schreibfehler";
    }
    // Read the final file again, parse it and compare it with the sequence still in RAM.
    File done=SD.open(path,FILE_READ);
    bool ok=done && done.size()==size && done.read(buf,size)==size;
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
    const char *leaf=strrchr(base,'/');leaf=leaf?leaf+1:base;
    if(subErr){
        Serial.printf("[OOK] sub skipped %s error=%s\n",base,subErr);
        snprintf(name,room,"Nur .ook: %s",subErr);
        return nullptr;
    }
    snprintf(path,sizeof(path),"%s.sub",base);snprintf(tmp,sizeof(tmp),"%s.subtmp",base);
    if(!writeChecked(path,tmp,reinterpret_cast<const uint8_t*>(sub.txt),sub.len)){
        Serial.printf("[OOK] sub save failed %s\n",path);
        snprintf(name,room,"Nur .ook: SD Fehler");
        return nullptr;
    }
    Serial.printf("[OOK] sub saved %s pulses=%lu of=%lu parts=%lu bytes=%u send=%s\n",path,
        (unsigned long)sub.info.pulses,(unsigned long)sub.info.total,(unsigned long)sub.info.parts,unsigned(sub.len),
        sub.sendable?sub.sendable:"ok");
    snprintf(name,room,"%s",leaf);
    snprintf(lastSub,sizeof(lastSub),"%s",path);
    return nullptr;
}
static void msText(char *buf,size_t n,const char *pre,uint32_t us,const char *post){
    snprintf(buf,n,"%s%lu,%02lu ms%s",pre,(unsigned long)(us/1000),(unsigned long)((us%1000+5)/10>99?99:(us%1000+5)/10),post);
}
static int screen(const TuneGrid &g,int khz,const Store &st,const Run &run,const char *note,bool noteOk){
    char buf[64];
    if(g.draw){tft.fillScreen(0);ultraNavPages=1;ultraPaintNav(false,0,false);}
    else if(g.key.tap && ultraNavHit(g.key.x,g.key.y)==1)return 99;
    snprintf(buf,sizeof(buf),"Impulse   %s MHz",MHz(khz).text);
    g.text(-1,buf,radioAccent());
    if(!run.have){
        g.text(0,"GFSK 156 kHz, Intern",SparkUI::menu().secondary);
        if(g.button(3,0,1,ultraOokSlow?"Messweg RadioLib":"Messweg direkt"))return 2;
        g.text(1,"2 s, Warten (1x) oder Dauer",SparkUI::menu().secondary);
        if(!note)g.text(2,"Eigenen Sender jetzt auslösen",SparkUI::menu().secondary);
        if(note)g.text(2,note,noteOk?radioAccent():orange);
        if(g.button(4,0,3,"Messen 2 s",true))return 0;
        if(g.button(4,1,3,"Auf Impuls",true))return 3;
        if(g.button(4,2,3,"Dauer",true))return 4;
    }else{
        const auto &r=*st.res;const auto &tm=r.tm;
        snprintf(buf,sizeof(buf),"%lu,%lu k/s   ",(unsigned long)(tm.rateHz/1000),(unsigned long)(tm.rateHz%1000/100));
        char gap[32];msText(gap,sizeof(gap),"Lücke ",tm.maxDt,"");
        strncat(buf,gap,sizeof(buf)-strlen(buf)-1);
        g.text(0,buf,SparkUI::menu().secondary);
        msText(buf,sizeof(buf),"",tm.minSegUs,"");
        char line[64];snprintf(line,sizeof(line),"%lu Impulse   ab %s",(unsigned long)r.pulses,buf);
        g.text(1,line,SparkUI::menu().text);
        const auto &d=run.dec;
        if(d.status==UltraOok::DecOk)snprintf(line,sizeof(line),"LSO1 %02X %02X %02X  x%u",d.data[0],d.data[1],d.data[2],unsigned(d.frames));
        else if(!r.pulses)snprintf(line,sizeof(line),"Kein Impuls erkannt");
        else snprintf(line,sizeof(line),"Unklar: %s",UltraOok::whyText(d.why));
        g.text(2,line,d.status==UltraOok::DecOk?radioAccent():orange);
        if(note)g.text(3,note,noteOk?radioAccent():orange);
        else if(tm.errors || tm.gaps || run.overflow || run.aborted){
            snprintf(line,sizeof(line),"%s%lu Fehler  %lu Lücken",run.aborted?"Abbruch  ":run.overflow?"Voll  ":"",
                     (unsigned long)tm.errors,(unsigned long)tm.gaps);
            g.text(3,line,orange);
        }
        if(g.button(4,0,3,"2 s",true))return 0;
        if(g.button(4,1,3,"Warten",true))return 3;
        if(g.button(4,2,3,run.saved?"Gespeichert":"Speichern",!run.saved))return 1;
    }
    if(run.have && g.button(5,0,1,"Dauer"))return 4;
    return -1;
}
// Returns an error text or nullptr. Measures on the internal antenna; the meter gets its choice back (N5).
static const char *panel(Module &mod,SX1262 &radio,int khz,bool &usb){
    const bool wasUsb=usb;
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
        const TuneGrid draw{int(tftWidth)-68,(tftWidth>tftHeight?46:60),{},true};
        if(dirty){GuitionCanvasGuard frame;screen(draw,khz,st,run,note,noteOk);dirty=false;}
        if(!key.tap){delay(12);continue;}
        const int action=screen({int(tftWidth)-68,(tftWidth>tftHeight?46:60),key,false},khz,st,run,note,noteOk);
        lastInput=millis();
        if(action==99)break;
        if(action==0){
            if(!st.block && !st.alloc()){note="Kein RAM frei";noteOk=false;dirty=true;continue;}
            run=Run{};run.number=++runs;run.slow=ultraOokSlow;note=nullptr;
            {
                GuitionCanvasGuard frame;
                tft.fillScreen(0);
                draw.text(1,"Messung 2 s ...",radioAccent());
                draw.text(2,"Bitte nicht bedienen",SparkUI::menu().secondary);
            }
            ultraToolStatus("Impulse");
            capture(mod,st,run);
            if(run.aborted && EscPress){meterInput();}
            lastInput=millis();
            UltraOok::detect(st.t,st.raw,run.n,run.windowUs,*st.res);
            run.dec=UltraOok::decode(*st.res);
            run.have=true;
            report(st,run);
            ultraToolStatus(MHz(khz).text);
            forgetTaps();
        }else if(action==3){
            // liri18-trig: wait for a pulse (max. 60 min), keep 0.3 s before and 2 s after it.
            if(!st.block && !st.alloc()){note="Kein RAM frei";noteOk=false;dirty=true;continue;}
            run=Run{};run.number=++runs;run.slow=ultraOokSlow;note=nullptr;
            {
                GuitionCanvasGuard frame;
                tft.fillScreen(0);
                draw.text(0,"Warte auf Impuls ...",radioAccent());
                draw.text(1,"max. 60 min, nur Empfang",SparkUI::menu().secondary);
                draw.text(2,"Eigenen Sender jetzt auslösen",SparkUI::menu().text);
                draw.text(3,"Zurück = Abbruch",SparkUI::menu().secondary);
            }
            ultraToolStatus("Warten");
            captureWait(mod,st,run,UltraOokTrig::maxWaitUs);
            if(run.aborted && EscPress){meterInput();}
            lastInput=millis();
            ultraToolStatus(MHz(khz).text);
            forgetTaps();
            if(!run.triggered){
                run.have=false;
                note=run.timeout?"Kein Impuls in 60 min":"Warten abgebrochen";noteOk=false;
            }else{
                UltraOok::detect(st.t,st.raw,run.n,run.windowUs,*st.res);
                run.dec=UltraOok::decode(*st.res);
                run.have=true;
                report(st,run);
            }
        }else if(action==4){
            // liri22 · Dauer: wait, save every signal as .ook + .sub, wait again. Ends with Zurück,
            // 10 min without a signal or an SD error. Receive only.
            if(!st.block && !st.alloc()){note="Kein RAM frei";noteOk=false;dirty=true;continue;}
            uint32_t count=0;const char *err=nullptr;
            char last[40]={};
            while(!ultraStopping() && !returnToMenu){
                run=Run{};run.number=++runs;run.slow=ultraOokSlow;
                {
                    GuitionCanvasGuard frame;
                    tft.fillScreen(0);
                    char line[48];snprintf(line,sizeof(line),"Dauer: %lu gespeichert",(unsigned long)count);
                    draw.text(-1,line,radioAccent());
                    draw.text(0,"Warte auf Signal ...",SparkUI::menu().text);
                    draw.text(1,last[0]?last:"jedes Signal = .sub",last[0]?radioAccent():SparkUI::menu().secondary);
                    draw.text(2,"max. 60 min Ruhe, nur Empfang",SparkUI::menu().secondary);
                    draw.text(3,"Zurück = Ende",SparkUI::menu().secondary);
                }
                ultraToolStatus("Dauer");
                captureWait(mod,st,run,UltraOokTrig::maxWaitUs);
                if(!run.triggered)break;
                UltraOok::detect(st.t,st.raw,run.n,run.windowUs,*st.res);
                run.dec=UltraOok::decode(*st.res);
                run.have=true;
                report(st,run);
                err=save(st,run,khz,saved,sizeof(saved));
                if(err)break;
                run.saved=true;++count;
                snprintf(last,sizeof(last),"%s",saved);
            }
            if(run.aborted && EscPress){meterInput();}
            Serial.printf("[OOK] dauer end count=%lu reason=%s\n",(unsigned long)count,
                err?err:run.timeout?"timeout":run.aborted?"abort":"stop");
            lastInput=millis();
            ultraToolStatus(MHz(khz).text);
            forgetTaps();
            static char sum[48];
            if(err){snprintf(sum,sizeof(sum),"%lu gesp., Fehler: %s",(unsigned long)count,err);noteOk=false;}
            else{snprintf(sum,sizeof(sum),"Dauer: %lu gespeichert",(unsigned long)count);noteOk=count>0;}
            note=sum;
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
    if(wasUsb)usb=ultraSelectAntenna(true);
    return nullptr;
}
} // namespace Pulse
#include "ultra_live_rec.inc"   // E1: gapless OOK recording (replaces liri23 LiveOok)
