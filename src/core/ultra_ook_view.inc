// liri10 · Sub-GHz → Datei öffnen → *.ook: read-only viewer for saved pulse sequences (LSOK v1).
// Included inside namespace UltraMeter by ultra_sub.inc. Reads the file once, never writes, renames
// or deletes it and never hands anything to a transmit path.
// liri18-ooksub: "Als .sub" writes a new RAW .sub next to it (ultra_ook_sub.h); sending stays in
// Datei öffnen → Senden with its own checks. The .ook itself is never changed.
namespace OokView {
using namespace UltraOokView;

struct Loaded {
    Review r;
    Seg *work=nullptr;                 // PSRAM, maxFileSegs entries
    char name[40]={};
    const char *error=nullptr;         // set when the file must not be shown
    char note[48]={};                  // result of "Als .sub"
    bool noteOk=false,saved=false;
    ~Loaded(){free(work);}
};
// Size check before any allocation; the file buffer is freed right after the check.
static void load(const String &path,Loaded &v){
    snprintf(v.name,sizeof(v.name),"%s",path.substring(path.lastIndexOf('/')+1).c_str());
    if(!sdcardMounted){v.error="SD fehlt";return;}
    File f=SD.open(path,FILE_READ);
    if(!f || f.isDirectory()){v.error="SD Lesefehler";return;}
    const uint32_t size=f.size();
    if(size<minFileBytes){f.close();v.error="Datei zu kurz";return;}
    if(size>maxFileBytes){f.close();v.error="Datei zu gross";return;}
    uint8_t *buf=static_cast<uint8_t*>(heap_caps_malloc(size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    v.work=static_cast<Seg*>(heap_caps_malloc(maxFileSegs*sizeof(Seg),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!buf || !v.work){free(buf);f.close();v.error="Kein RAM frei";return;}
    const bool read=f.read(buf,size)==size;
    f.close();
    if(!read){free(buf);v.error="SD Lesefehler";return;}
    const bool ok=check(buf,size,v.work,maxFileSegs,v.r);
    free(buf);
    v.r.o.segs=nullptr;                // pointed into buf
    if(!ok)v.error=v.r.file!=FileOk?fileText(v.r.file):metaText(v.r.meta);
}
static void line(char *out,size_t n,const Seg &s,uint32_t index){
    const char *st=s.state==On?"EIN":s.state==Off?"AUS":"Lücke";
    const char *mark=s.flags&LongOn?"  Träger":s.flags&Short?"  kurz":s.flags&(GapBefore|GapAfter)?"  an Lücke":
                     s.flags&(TruncStart|TruncEnd)?"  Rand":"";
    // Durations in ms with µs resolution (the watch font has no µ).
    snprintf(out,n,"%lu  %s  %lu,%03lu ms%s",(unsigned long)index+1,st,(unsigned long)(s.dur/1000),(unsigned long)(s.dur%1000),mark);
}
static uint16_t colour(const Seg &s){return s.state==On?radioAccent():s.state==Off?SparkUI::menu().secondary:orange;}
static int perPage(const TuneGrid &g){int k=4*g.h/30;return k<4?4:k>8?8:k;}

// page 0 = overview, page >= 1 = segment list. Returns -1 none, 99 back, 1 list, 0 overview, 2..5 paging.
static int screen(const TuneGrid &g,const Loaded &v,uint32_t first){
    char buf[64],num[24];
    if(g.draw)tft.fillScreen(0);
    const Review &r=v.r;const Parsed &o=r.o;
    if(v.error){
        g.text(-1,v.name,radioAccent());
        g.text(1,"Datei nicht anzeigbar",SparkUI::menu().text);
        g.text(2,v.error,orange);
        g.text(3,"Datei unverändert",SparkUI::menu().secondary);
        if(g.button(5,0,1,"Zurück"))return 99;
        return -1;
    }
    const uint32_t n=o.count;
    if(first==UINT32_MAX){
        g.text(-1,v.name,radioAccent());
        const uint32_t ms=o.windowUs/1000;
        snprintf(buf,sizeof(buf),"%s MHz   %lu,%02lu s",MHz(int(o.meta.freqHz/1000)).text,(unsigned long)(ms/1000),(unsigned long)(ms%1000/10));
        g.text(0,buf,SparkUI::menu().text);
        snprintf(buf,sizeof(buf),"%lu,%lu k/s   %u %s",(unsigned long)(o.rateHz/1000),(unsigned long)(o.rateHz%1000/100),unsigned(o.gaps),o.gaps==1?"Lücke":"Lücken");
        if(o.errors){snprintf(num,sizeof(num),"  %lu Fehler",(unsigned long)o.errors);strncat(buf,num,sizeof(buf)-strlen(buf)-1);}
        g.text(1,buf,SparkUI::menu().secondary);
        Pulse::msText(num,sizeof(num),"",o.minSegUs,"");
        snprintf(buf,sizeof(buf),"%lu Impulse   ab %s",(unsigned long)r.on,num);
        g.text(2,buf,SparkUI::menu().text);
        const Decode &d=o.dec;
        if(d.status==DecOk)snprintf(buf,sizeof(buf),"LSO1 %02X %02X %02X  x%u",d.data[0],d.data[1],d.data[2],unsigned(d.frames));
        else if(!r.on)snprintf(buf,sizeof(buf),"Kein Impuls erkannt");
        else snprintf(buf,sizeof(buf),"Unklar: %s",whyLong(d.why));
        g.text(3,buf,d.status==DecOk?radioAccent():orange);
        // Status: deviation first, then incomplete recording, else verified.
        if(!r.same)snprintf(buf,sizeof(buf),"Abweichung: neu %s",r.fresh.status==DecOk?"LSO1 OK":whyLong(r.fresh.why));
        else if(o.meta.flags&2)snprintf(buf,sizeof(buf),"Unvollständig: Abbruch");
        else if(o.meta.flags&1)snprintf(buf,sizeof(buf),"Unvollständig: Puffer voll");
        else if(o.meta.flags&4)snprintf(buf,sizeof(buf),"Unvollständig: Liste voll");
        else snprintf(buf,sizeof(buf),"Datei geprüft");
        if(v.note[0])g.text(4,v.note,v.noteOk?radioAccent():orange);
        else g.text(4,buf,(!r.same || r.incomplete())?orange:SparkUI::menu().secondary);
        if(g.button(5,0,3,"Liste",n>0))return n?1:-1;
        if(g.button(5,1,3,"Als .sub",!v.saved))return v.saved?-1:6;
        if(g.button(5,2,3,"Zurück"))return 99;
        return -1;
    }
    const int k=perPage(g);
    snprintf(buf,sizeof(buf),"Segmente %lu-%lu / %lu",(unsigned long)first+1,(unsigned long)(first+k<n?first+k:n),(unsigned long)n);
    g.text(-1,buf,radioAccent());
    if(g.draw){
        const int top=62,pitch=4*g.h/k;
        for(int i=0;i<k && first+i<n;i++){
            line(buf,sizeof(buf),v.work[first+i],first+i);
            ultraText(buf,34+g.w/2,top+i*pitch+pitch/2-3,g.w-12,colour(v.work[first+i]),0);
        }
    }
    static const char *pg[]={"<<","<",">",">>"};
    for(int c=0;c<4;c++)if(g.button(4,c,4,pg[c]))return 2+c;
    if(g.button(5,0,2,"Übersicht"))return 0;
    if(g.button(5,1,2,"Zurück"))return 99;
    return -1;
}

// liri18-ooksub · .ook → RAW .sub in the same folder. Only complete pulses; the result must pass the
// same checks as Datei öffnen → Senden (UltraSub::inspect + UltraSubRaw::build), else nothing is
// written. Temporary file, full read-back compare, then rename. Never overwrites a file.
static void saveSub(const String &path,Loaded &v){
    auto fail=[&](const char *e){snprintf(v.note,sizeof(v.note),"Nicht gespeichert: %s",e);v.noteOk=false;
                                 Serial.printf("[OOK] sub %s error=%s\n",v.name,e);};
    if(v.error || v.saved)return;
    if(!sdcardMounted)return fail("SD fehlt");
    const uint32_t n=v.r.o.count;
    const size_t cap=UltraOokSub::room(n);
    char *txt=static_cast<char*>(heap_caps_malloc(cap,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    int32_t *seg=static_cast<int32_t*>(heap_caps_malloc((n+1)*sizeof(int32_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    struct Free {void *a,*b;~Free(){free(a);free(b);}} release{txt,seg};
    if(!txt || !seg)return fail("Kein RAM frei");
    UltraOokSub::Info info;
    const char *e=UltraOokSub::convert(v.work,n,v.r.o.meta.freqHz,txt,cap,info);
    if(e)return fail(e);
    ::UltraSub::Summary meta;
    e=::UltraSub::inspect(reinterpret_cast<const uint8_t*>(txt),info.len,meta);
    ::UltraSubRaw::Plan plan;plan.seg=seg;plan.cap=n+1;
    if(!e)e=::UltraSubRaw::build(reinterpret_cast<const uint8_t*>(txt),info.len,meta,plan);
    if(e)return fail(e);
    if(SD.totalBytes()<=SD.usedBytes()+info.len+65536ULL)return fail("SD voll");
    const String base=path.substring(0,path.lastIndexOf('.'));
    char dst[128]={},tmp[128]={};
    for(int i=1;i<100 && !dst[0];i++){
        char name[128],part[128];
        if(i==1){snprintf(name,sizeof(name),"%s.sub",base.c_str());snprintf(part,sizeof(part),"%s.subtmp",base.c_str());}
        else{snprintf(name,sizeof(name),"%s_%d.sub",base.c_str(),i);snprintf(part,sizeof(part),"%s_%d.subtmp",base.c_str(),i);}
        if(!SD.exists(name) && !SD.exists(part)){memcpy(dst,name,sizeof(dst));memcpy(tmp,part,sizeof(tmp));}
    }
    if(!dst[0])return fail("kein freier Name");
    File f=SD.open(tmp,FILE_WRITE);
    bool ok=f && f.write(reinterpret_cast<const uint8_t*>(txt),info.len)==info.len;
    if(f)f.close();
    File back=SD.open(tmp,FILE_READ);
    ok=ok && back && back.size()==info.len;
    char chunk[256];
    for(size_t i=0;ok && i<info.len;i+=sizeof(chunk)){
        const size_t k=info.len-i<sizeof(chunk)?info.len-i:sizeof(chunk);
        ok=back.read(reinterpret_cast<uint8_t*>(chunk),k)==k && !memcmp(chunk,txt+i,k);
    }
    if(back)back.close();
    if(!ok || ultraStopping() || SD.exists(dst) || !SD.rename(tmp,dst)){
        SD.remove(tmp);
        return fail("SD Schreibfehler");
    }
    const char *leaf=strrchr(dst,'/');leaf=leaf?leaf+1:dst;
    snprintf(v.note,sizeof(v.note),"%s: %s",info.parts>1?"Teil gespeichert":"Gespeichert",leaf);
    v.noteOk=true;v.saved=true;
    Serial.printf("[OOK] sub saved %s pulses=%lu of=%lu parts=%lu values=%u span=%lu bytes=%u\n",dst,
        (unsigned long)info.pulses,(unsigned long)info.total,(unsigned long)info.parts,unsigned(plan.n),
        (unsigned long)plan.spanUs,unsigned(info.len));
}

static void review(const String &path){
    UltraViewing viewing;
    Loaded v;
    load(path,v);
    if(v.error)Serial.printf("[OOK] view %s error=%s\n",v.name,v.error);
    else Serial.printf("[OOK] view %s segs=%lu on=%lu gap=%lu dec=%s frames=%u data=%02X%02X%02X%02X same=%d fresh=%s flags=%u\n",v.name,
        (unsigned long)v.r.o.count,(unsigned long)v.r.on,(unsigned long)v.r.gap,whyText(v.r.o.dec.why),unsigned(v.r.o.dec.frames),
        v.r.o.dec.data[0],v.r.o.dec.data[1],v.r.o.dec.data[2],v.r.o.dec.data[3],int(v.r.same),whyText(v.r.fresh.why),unsigned(v.r.o.meta.flags));
    forgetTaps();
    uint32_t first=UINT32_MAX;          // UINT32_MAX = overview
    bool dirty=true;
    while(!ultraStopping() && !returnToMenu){
        TuneInput key=meterInput();
        if(key.back)break;
        if(ultraOverlayBusy()){dirty=true;delay(12);continue;}
        const TuneGrid draw{int(tftWidth)-68,(int(tftHeight)-80)/6,{},true};
        const int k=perPage(draw);
        const uint32_t n=v.error?0:v.r.o.count;
        if(key.dir && first!=UINT32_MAX && n){            // hardware arrows / footer page through the list
            const int64_t to=int64_t(first)+int64_t(key.dir)*k;
            first=to<0?0:uint32_t(to)>=n?first:uint32_t(to);
            dirty=true;
        }
        if(dirty){GuitionCanvasGuard frame;screen(draw,v,first);dirty=false;}
        if(!key.tap){delay(12);continue;}
        const int a=screen({int(tftWidth)-68,(int(tftHeight)-80)/6,key,false},v,first);
        if(a==99)break;
        if(a<0)continue;
        if(a==6){saveSub(path,v);dirty=true;continue;}
        const uint32_t last=n?(n-1)/k*k:0;
        if(a==1)first=0;
        else if(a==0)first=UINT32_MAX;
        else if(a==2)first=first>=uint32_t(10*k)?first-10*k:0;
        else if(a==3)first=first>=uint32_t(k)?first-k:0;
        else if(a==4)first=first+k<=last?first+k:last;
        else if(a==5)first=first+10*k<=last?first+10*k:last;
        if(first!=UINT32_MAX)Serial.printf("[OOK] view page first=%lu of=%lu\n",(unsigned long)first+1,(unsigned long)n);
        else Serial.printf("[OOK] view overview\n");
        dirty=true;
    }
    forgetTaps();
}
} // namespace OokView
