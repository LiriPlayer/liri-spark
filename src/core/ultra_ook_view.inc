// liri10 · Sub-GHz → Datei öffnen → *.ook: read-only viewer for saved pulse sequences (LSOK v1).
// Included inside namespace UltraMeter by ultra_sub.inc. Reads the file once, never writes, renames
// or deletes it and never hands anything to a transmit path.
namespace OokView {
using namespace UltraOokView;

struct Loaded {
    Review r;
    Seg *work=nullptr;                 // PSRAM, maxFileSegs entries
    char name[40]={};
    const char *error=nullptr;         // set when the file must not be shown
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
static uint16_t colour(const Seg &s){return s.state==On?mint:s.state==Off?muted:orange;}
static int perPage(const TuneGrid &g){int k=4*g.h/30;return k<4?4:k>8?8:k;}

// page 0 = overview, page >= 1 = segment list. Returns -1 none, 99 back, 1 list, 0 overview, 2..5 paging.
static int screen(const TuneGrid &g,const Loaded &v,uint32_t first){
    char buf[64],num[24];
    if(g.draw)tft.fillScreen(0);
    const Review &r=v.r;const Parsed &o=r.o;
    if(v.error){
        g.text(-1,v.name,mint);
        g.text(1,"Datei nicht anzeigbar",white);
        g.text(2,v.error,orange);
        g.text(3,"Datei unverändert",muted);
        if(g.button(5,0,1,"Zurück"))return 99;
        return -1;
    }
    const uint32_t n=o.count;
    if(first==UINT32_MAX){
        g.text(-1,v.name,mint);
        const uint32_t ms=o.windowUs/1000;
        snprintf(buf,sizeof(buf),"%s MHz   %lu,%02lu s",MHz(int(o.meta.freqHz/1000)).text,(unsigned long)(ms/1000),(unsigned long)(ms%1000/10));
        g.text(0,buf,white);
        snprintf(buf,sizeof(buf),"%lu,%lu k/s   %u %s",(unsigned long)(o.rateHz/1000),(unsigned long)(o.rateHz%1000/100),unsigned(o.gaps),o.gaps==1?"Lücke":"Lücken");
        if(o.errors){snprintf(num,sizeof(num),"  %lu Fehler",(unsigned long)o.errors);strncat(buf,num,sizeof(buf)-strlen(buf)-1);}
        g.text(1,buf,muted);
        Pulse::msText(num,sizeof(num),"",o.minSegUs,"");
        snprintf(buf,sizeof(buf),"%lu Impulse   ab %s",(unsigned long)r.on,num);
        g.text(2,buf,white);
        const Decode &d=o.dec;
        if(d.status==DecOk)snprintf(buf,sizeof(buf),"LSO1 %02X %02X %02X  x%u",d.data[0],d.data[1],d.data[2],unsigned(d.frames));
        else if(!r.on)snprintf(buf,sizeof(buf),"Kein Impuls erkannt");
        else snprintf(buf,sizeof(buf),"Unklar: %s",whyLong(d.why));
        g.text(3,buf,d.status==DecOk?mint:orange);
        // Status: deviation first, then incomplete recording, else verified.
        if(!r.same)snprintf(buf,sizeof(buf),"Abweichung: neu %s",r.fresh.status==DecOk?"LSO1 OK":whyLong(r.fresh.why));
        else if(o.meta.flags&2)snprintf(buf,sizeof(buf),"Unvollständig: Abbruch");
        else if(o.meta.flags&1)snprintf(buf,sizeof(buf),"Unvollständig: Puffer voll");
        else if(o.meta.flags&4)snprintf(buf,sizeof(buf),"Unvollständig: Liste voll");
        else snprintf(buf,sizeof(buf),"Datei geprüft, nur Ansicht");
        g.text(4,buf,(!r.same || r.incomplete())?orange:muted);
        if(g.button(5,0,2,"Liste",n>0))return n?1:-1;
        if(g.button(5,1,2,"Zurück"))return 99;
        return -1;
    }
    const int k=perPage(g);
    snprintf(buf,sizeof(buf),"Segmente %lu-%lu / %lu",(unsigned long)first+1,(unsigned long)(first+k<n?first+k:n),(unsigned long)n);
    g.text(-1,buf,mint);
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

static void review(const String &path){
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
