// liri9: receive-only OOK analysis of SX1262 GetRssiInst samples. Pure C++ (no Arduino),
// identical on the watch and in the PC tests. Nothing here transmits or replays anything.
//
// Sample: t = µs since capture start (monotonic), raw = GetRssiInst byte, signal = -raw/2 dBm.
// Smaller raw = stronger signal. raw == 0 marks a failed read (never treated as "carrier off").
// Internally L = 255 - raw (0.5 dB units, larger = stronger).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace UltraOok {

constexpr uint32_t blockUs=10000;      // noise floor block
constexpr int floorSpan=4;             // floor = min of block p20 over +-4 blocks (+-40 ms)
constexpr int maxBlocks=4096;          // up to 40.96 s of samples (erhöht, PSRAM vorhanden)
constexpr uint32_t quietUs=6000;       // OFF >= 6 ms separates messages
constexpr uint32_t longOnUs=20000;     // ON > 20 ms = carrier or floor step, not an OOK pulse
constexpr int minPulses=8;             // a complete message needs at least 8 ON pulses
constexpr int histBins=1024;           // 1 µs bins, last bin = ">= 1023 µs"

static inline int level(uint8_t raw){return 255-int(raw);}
static inline int dbmTenths(int L){return (L-255)*5;}   // L -> dBm*10

// ---------- 1 · timing ----------
struct Timing {
    uint32_t samples=0,valid=0,errors=0,durUs=0,rateHz=0;
    uint32_t p50=0,p95=0,p99=0,p999=0,maxDt=0,maxAt=0;
    uint32_t minSegUs=0,glitchUs=0,gapUs=0,gaps=0,gapTotalUs=0;
    uint32_t hist[histBins];
};
static uint32_t quantile(const uint32_t *h,uint32_t total,uint32_t perMille){
    if(!total)return 0;
    const uint64_t want=(uint64_t(total)*perMille+999)/1000;
    uint64_t sum=0;
    for(int i=0;i<histBins;i++){sum+=h[i];if(sum>=want)return uint32_t(i);}
    return histBins-1;
}
// Intervals between consecutive successful samples. Derives the minimum reliable segment
// (>= 30 µs, >= 5 typical sample intervals, >= 2 x p99), glitch limit and gap limit from them.
static void timing(const uint32_t *t,const uint8_t *raw,uint32_t n,uint32_t windowUs,Timing &tm){
    memset(&tm,0,sizeof(tm));
    tm.samples=n;tm.durUs=windowUs;
    uint32_t prev=0;bool have=false;
    for(uint32_t i=0;i<n;i++){
        if(!raw[i]){++tm.errors;continue;}
        ++tm.valid;
        if(have){
            const uint32_t dt=t[i]-prev;
            ++tm.hist[dt<histBins?dt:histBins-1];
            if(dt>tm.maxDt){tm.maxDt=dt;tm.maxAt=prev;}
        }
        prev=t[i];have=true;
    }
    const uint32_t m=tm.valid>1?tm.valid-1:0;
    tm.p50=quantile(tm.hist,m,500);tm.p95=quantile(tm.hist,m,950);
    tm.p99=quantile(tm.hist,m,990);tm.p999=quantile(tm.hist,m,999);
    tm.rateHz=windowUs?uint32_t(uint64_t(tm.valid)*1000000ULL/windowUs):0;
    uint32_t seg=30;
    if(5*tm.p50>seg)seg=5*tm.p50;
    if(2*tm.p99>seg)seg=2*tm.p99;
    tm.minSegUs=seg;tm.glitchUs=seg/2;tm.gapUs=seg;
    // A gap is a missing stretch long enough to hide a complete reliable segment.
    have=false;
    for(uint32_t i=0;i<n;i++){
        if(!raw[i])continue;
        if(have && t[i]-prev>=tm.gapUs){++tm.gaps;tm.gapTotalUs+=t[i]-prev;}
        prev=t[i];have=true;
    }
}

// ---------- 2 · pulse and pause detection ----------
enum : uint8_t {Off=0,On=1,Gap=2};
enum : uint8_t {TruncStart=1,TruncEnd=2,GapBefore=4,GapAfter=8,Short=16,LongOn=32};
struct Seg {uint32_t start,dur;uint8_t state,flags,snr;uint16_t samples;};
struct Levels {
    int floorMedian=0,noise=0,onDelta=0,offDelta=0,blocks=0;
    uint8_t floorL[maxBlocks];
};
struct Result {
    Timing tm;
    Levels lv;
    Seg *seg=nullptr;
    uint32_t cap=0,count=0;
    bool full=false;
    uint32_t glitches=0,pulses=0,groups=0,complete=0;
};
static int pct(const uint16_t *h,int total,int perCent){
    int want=(total*perCent+99)/100,sum=0;
    for(int i=0;i<256;i++){sum+=h[i];if(sum>=want)return i;}
    return 255;
}
// Local floor = 20th percentile of L per 10-ms block, smoothed over +-40 ms (see below). Noise = min(p25 over blocks of (p90 - p20),
// 3 x median over blocks of (p20 - p5)). The second term only looks below the floor and stays
// valid when nearly every block contains carrier.
static void levels(const uint32_t *t,const uint8_t *raw,uint32_t n,uint32_t windowUs,Levels &lv){
    memset(&lv,0,sizeof(lv));
    int blocks=int(windowUs/blockUs)+1;
    if(blocks>maxBlocks)blocks=maxBlocks;
    lv.blocks=blocks;
    // Static scratch: keeps ~2.5 KB off the small tool stack. Single caller at a time.
    // 24.12.2026: 16 KB from the heap (PSRAM on the watch) instead of static internal RAM, which
    // WiFi needs. Allocated once, on the first evaluation.
    static int16_t *p20=nullptr;
    if(!p20)p20=(int16_t*)malloc(size_t(maxBlocks)*4+3*256*sizeof(uint16_t));
    if(!p20){lv.blocks=1;lv.onDelta=lv.offDelta=255;return;} // nothing detected, no crash
    uint8_t *const spread=(uint8_t*)(p20+maxBlocks),*const lower=spread+maxBlocks;
    uint16_t *const h=(uint16_t*)(p20+2*maxBlocks),*const fh=h+256,*const sh=fh+256; // B6: same block, was static internal RAM
    constexpr size_t histBytes=256*sizeof(uint16_t);
    uint32_t i=0;
    int known=0;
    for(int b=0;b<blocks;b++){
        memset(h,0,histBytes);
        int total=0;
        const uint32_t end=b+1==blocks?0xffffffffu:uint32_t(b+1)*blockUs;
        for(;i<n && t[i]<end;i++)if(raw[i]){++h[level(raw[i])];++total;}
        if(total<8){p20[b]=-1;spread[b]=lower[b]=0;continue;}
        p20[b]=int16_t(pct(h,total,20));
        spread[b]=uint8_t(pct(h,total,90)-p20[b]);
        lower[b]=uint8_t(p20[b]-pct(h,total,5));
        ++known;
    }
    // Median floor and noise across known blocks (counting sort, 256 levels).
    memset(fh,0,histBytes);memset(sh,0,histBytes);
    for(int b=0;b<blocks;b++)if(p20[b]>=0){++fh[p20[b]];++sh[spread[b]];}
    lv.floorMedian=known?pct(fh,known,50):0;
    lv.noise=known?pct(sh,known,25):0;
    memset(sh,0,histBytes);
    for(int b=0;b<blocks;b++)if(p20[b]>=0)++sh[lower[b]];
    if(known && 3*pct(sh,known,50)<lv.noise)lv.noise=3*pct(sh,known,50);
    if(lv.noise<2)lv.noise=2;
    lv.onDelta=2*lv.noise+6;if(lv.onDelta<12)lv.onDelta=12;     // >= 6 dB above floor
    lv.offDelta=lv.onDelta/2;if(lv.offDelta<6)lv.offDelta=6;      // >= 3 dB, hysteresis
    // Floor per block: median of the neighbouring block floors (+-40 ms) that lie within 6 dB
    // of the lowest one. Carrier-dominated blocks drop out, a slow drift stays unbiased.
    for(int b=0;b<blocks;b++){
        int lo=256,vals[2*floorSpan+1],m=0;
        for(int k=b-floorSpan;k<=b+floorSpan;k++)
            if(k>=0 && k<blocks && p20[k]>=0 && p20[k]<lo)lo=p20[k];
        for(int k=b-floorSpan;k<=b+floorSpan;k++)
            if(k>=0 && k<blocks && p20[k]>=0 && p20[k]<=lo+12)vals[m++]=p20[k];
        for(int x=1;x<m;x++)for(int y=x;y>0 && vals[y-1]>vals[y];y--){int v=vals[y];vals[y]=vals[y-1];vals[y-1]=v;}
        lv.floorL[b]=uint8_t(m?vals[m/2]:lv.floorMedian);
    }
}
static void push(Result &r,const Seg &s){
    if(r.count<r.cap)r.seg[r.count++]=s;else r.full=true;
}
// Message bounds starting at ON segment i. Returns end index (exclusive).
static uint32_t groupEnd(const Result &r,uint32_t i){
    uint32_t j=i;
    while(j<r.count && r.seg[j].state!=Gap && !(r.seg[j].state==Off && r.seg[j].dur>=quietUs))++j;
    return j;
}
// At least quietUs of observed silence before / after the message (a truncated or post-gap
// pause still counts when the observed part alone is long enough).
static bool quietBefore(const Result &r,uint32_t i){
    return i>0 && r.seg[i-1].state==Off && r.seg[i-1].dur>=quietUs;
}
static bool quietAfter(const Result &r,uint32_t j){
    return j<r.count && r.seg[j].state==Off && r.seg[j].dur>=quietUs;
}
// Hysteresis with real time differences. A crossing is committed only after the new state
// held for glitchUs; its edge sits midway between the last old and first new sample.
// Any interval >= gapUs or a failed read ends the segment and inserts a Gap segment.
static void detect(const uint32_t *t,const uint8_t *raw,uint32_t n,uint32_t windowUs,Result &r){
    timing(t,raw,n,windowUs,r.tm);
    levels(t,raw,n,windowUs,r.lv);
    r.count=0;r.full=false;r.glitches=r.pulses=r.groups=r.complete=0;
    const Timing &tm=r.tm;
    const Levels &lv=r.lv;
    Seg cur{};bool open=false,pending=false,lost=false;
    uint32_t edge=0,prevT=0,pendSamples=0;int pendPeak=0,peak=0;
    int32_t sum=0,pendSum=0;   // sum of (L - floor) in the current segment, for its mean level
    auto floorAt=[&](uint32_t ts){uint32_t b=ts/blockUs;return int(lv.floorL[b<uint32_t(lv.blocks)?b:lv.blocks-1]);};
    auto close=[&](uint32_t end,uint8_t flags){
        cur.dur=end-cur.start;cur.flags|=flags;
        cur.snr=uint8_t(peak<0?0:peak>255?255:peak);
        if(cur.state==On && cur.dur>longOnUs)cur.flags|=LongOn;
        if(cur.dur<tm.minSegUs && !(cur.flags&(TruncStart|TruncEnd|GapBefore|GapAfter)))cur.flags|=Short;
        push(r,cur);open=false;
    };
    for(uint32_t i=0;i<n;i++){
        if(!raw[i]){lost=true;continue;}
        const int L=level(raw[i]),f=floorAt(t[i]),above=L-f;
        if(open && (lost || t[i]-prevT>=tm.gapUs)){
            close(prevT,GapAfter);
            Seg g{prevT,t[i]-prevT,Gap,0,0,0};push(r,g);
            pending=false;
        }
        lost=false;
        if(!open){
            // First sample of the capture or first sample after a gap: start unknown.
            cur=Seg{t[i],0,uint8_t(above>=lv.onDelta?On:Off),uint8_t(r.count?GapBefore:TruncStart),0,1};
            peak=above;sum=above;open=true;pending=false;prevT=t[i];
            continue;
        }
        // ON ends below half of the mean pulse level in dB (at least offDelta): strong pulses
        // end cleanly even when the floor estimate is a few dB off.
        int offAt=lv.offDelta;
        if(cur.state==On && cur.samples){const int half=int(sum/int32_t(cur.samples))/2;if(half>offAt)offAt=half;}
        const bool want=cur.state==On?above>=offAt:above>=lv.onDelta;
        if(want!=(cur.state==On)){
            if(!pending){pending=true;edge=prevT+(t[i]-prevT)/2;pendSamples=0;pendPeak=above;pendSum=0;}
            ++pendSamples;pendSum+=above;if(above>pendPeak)pendPeak=above;
            if(t[i]-edge>=tm.glitchUs && pendSamples>=2){
                close(edge,0);
                cur=Seg{edge,0,uint8_t(want?On:Off),0,0,uint16_t(pendSamples)};
                peak=pendPeak;sum=pendSum;open=true;pending=false;
            }
        }else{
            if(pending){++r.glitches;pending=false;}   // glitch samples are ignored
            if(cur.samples<65535){++cur.samples;sum+=above;}
            if(above>peak)peak=above;
        }
        prevT=t[i];
    }
    if(open)close(windowUs>prevT?windowUs:prevT,TruncEnd);
    // Messages: ON runs separated by OFF >= quietUs, gaps or the capture edges.
    for(uint32_t i=0;i<r.count;){
        if(r.seg[i].state!=On){++i;continue;}
        const uint32_t j=groupEnd(r,i);
        int pulses=0;bool clean=true;
        for(uint32_t k=i;k<j;k++){
            if(r.seg[k].state==On)++pulses;
            if(r.seg[k].flags&(TruncStart|TruncEnd|GapBefore|GapAfter|Short|LongOn))clean=false;
        }
        r.pulses+=pulses;++r.groups;
        if(clean && quietBefore(r,i) && quietAfter(r,j) && pulses>=minPulses)++r.complete;
        i=j>i?j:i+1;
    }
}
// ---------- 4 · own test format "LSO1" (see vorbereitung/liri-spark/liri9/FORMAT.md) ----------
// T = 500 µs. Sync ON 8T + OFF 4T, 32 bits MSB first (0 = ON 1T OFF 3T, 1 = ON 3T OFF 1T),
// end ON 1T, then OFF >= 12T. Bytes: 3 payload + CRC-8 (poly 0x07, init 0) over the payload.
enum : uint8_t {DecNone=0,DecOk=1,DecUnclear=2};
enum : uint8_t {WhyOk=0,WhyNoSync=1,WhyTiming=2,WhyLength=3,WhyCrc=4,WhyGap=5,WhyTrunc=6,WhyAmbiguous=7,WhyNone=8};
struct Decode {uint8_t status=DecNone,why=WhyNone,frames=0,bad=0,len=0;uint8_t data[4]={};uint32_t tUs=0;};
static uint8_t crc8(const uint8_t *p,int n){
    uint8_t c=0;
    for(int i=0;i<n;i++){c^=p[i];for(int b=0;b<8;b++)c=uint8_t(c&0x80?(c<<1)^0x07:c<<1);}
    return c;
}
static uint8_t decodeFrame(const Seg *s,uint32_t k,bool before,bool after,uint8_t out[4],uint32_t &T){
    if(k<2 || s[0].state!=On)return WhyNoSync;
    T=s[0].dur/8;
    if(T<350 || T>700 || s[1].state!=Off || s[1].dur<3*T || s[1].dur>5*T)return WhyNoSync;
    for(uint32_t i=0;i<k;i++){
        if(s[i].flags&(GapBefore|GapAfter))return WhyGap;
        if(s[i].flags&(TruncStart|TruncEnd))return WhyTrunc;
    }
    if(!before || !after)return WhyTrunc;
    if(k!=67)return WhyLength;
    auto isShort=[&](uint32_t d){return d*10>=T*5 && d*10<=T*18;};
    auto isLong=[&](uint32_t d){return d*10>=T*22 && d*10<=T*42;};
    uint8_t b[4]={};
    for(int i=0;i<32;i++){
        const uint32_t on=s[2+2*i].dur,off=s[3+2*i].dur;
        int bit;
        if(isShort(on) && isLong(off))bit=0;
        else if(isLong(on) && isShort(off))bit=1;
        else return WhyTiming;
        b[i/8]=uint8_t(b[i/8]<<1|bit);
    }
    if(!isShort(s[66].dur))return WhyTiming;
    if(crc8(b,3)!=b[3])return WhyCrc;
    memcpy(out,b,4);
    return WhyOk;
}
// All messages in the capture. OK only if at least one frame passes and all passing frames agree.
static Decode decode(const Result &r){
    Decode d;
    uint32_t i=0;
    bool any=false,sync=false;uint8_t firstWhy=WhyNone;   // sync: a frame with a valid LSO1 sync failed
    while(i<r.count){
        if(r.seg[i].state!=On){++i;continue;}
        const uint32_t j=groupEnd(r,i);
        const bool before=quietBefore(r,i),after=quietAfter(r,j);
        uint8_t data[4];uint32_t T=0;
        const uint8_t why=decodeFrame(r.seg+i,j-i,before,after,data,T);
        if(why==WhyOk){
            if(!any){memcpy(d.data,data,4);d.tUs=T;any=true;}
            else if(memcmp(d.data,data,4))firstWhy=WhyAmbiguous;
            if(d.frames<255)++d.frames;
        }else if(why!=WhyNoSync){
            if(d.bad<255)++d.bad;
            if((!sync && firstWhy!=WhyAmbiguous) || firstWhy==WhyNone)firstWhy=why;
            sync=true;
        }else if(firstWhy==WhyNone)firstWhy=WhyNoSync;
        i=j>i?j:i+1;
    }
    if(any && firstWhy!=WhyAmbiguous){d.status=DecOk;d.why=WhyOk;d.len=4;}
    else if(any){d.status=DecUnclear;d.why=WhyAmbiguous;d.len=0;memset(d.data,0,4);}
    else if(r.count){d.status=DecUnclear;d.why=firstWhy==WhyNone?WhyNoSync:firstWhy;}
    return d;
}
static const char *whyText(uint8_t why){
    switch(why){
        case WhyOk:return "OK";
        case WhyNoSync:return "unbekannt";
        case WhyTiming:return "Zeiten falsch";
        case WhyLength:return "Länge falsch";
        case WhyCrc:return "Prüfsumme falsch";
        case WhyGap:return "Messlücke";
        case WhyTrunc:return "abgeschnitten";
        case WhyAmbiguous:return "mehrdeutig";
        default:return "keine Folge";
    }
}

// ---------- 3 · file format "LSOK" v1 (see FORMAT.md) ----------
constexpr uint16_t fileVersion=1,headerBytes=80;
constexpr uint32_t maxFileSegs=65535;  // Maximal 4096 Segmente —chip-seitig maximal (16-bit), chip kann es
struct Meta {
    uint32_t freqHz=0;uint8_t modem=1,antenna=0;uint16_t rxBw100Hz=1562;
    uint16_t flags=0; // 1 overflow, 2 aborted, 4 segment list full
};
static uint32_t crc32(const uint8_t *p,uint32_t n,uint32_t c=0){
    c=~c;
    for(uint32_t i=0;i<n;i++){c^=p[i];for(int b=0;b<8;b++)c=(c>>1)^(0xEDB88320u&(0u-(c&1)));}
    return ~c;
}
static inline void put16(uint8_t *p,uint32_t v){p[0]=uint8_t(v);p[1]=uint8_t(v>>8);}
static inline void put32(uint8_t *p,uint32_t v){put16(p,v);put16(p+2,v>>16);}
static inline uint32_t get16(const uint8_t *p){return uint32_t(p[0])|uint32_t(p[1])<<8;}
static inline uint32_t get32(const uint8_t *p){return get16(p)|get16(p+2)<<16;}
static inline uint16_t sat16(uint32_t v){return uint16_t(v>65535?65535:v);}
static uint32_t fileSize(const Result &r){
    const uint32_t n=r.count<maxFileSegs?r.count:maxFileSegs;
    return headerBytes+8*n+4;
}
// Writes the complete file image into out (fileSize bytes). Returns the size.
static uint32_t encode(const Result &r,const Decode &d,const Meta &m,uint8_t *out){
    const uint32_t n=r.count<maxFileSegs?r.count:maxFileSegs;
    memset(out,0,headerBytes);
    memcpy(out,"LSOK",4);
    put16(out+4,fileVersion);put16(out+6,headerBytes);
    put32(out+8,m.freqHz);put32(out+12,1000);
    out[16]=m.modem;out[17]=m.antenna;put16(out+18,m.rxBw100Hz);
    const Timing &tm=r.tm;
    put32(out+20,tm.durUs);put32(out+24,tm.samples);put32(out+28,tm.valid);put32(out+32,tm.errors);
    put32(out+36,tm.rateHz);
    put16(out+40,sat16(tm.p50));put16(out+42,sat16(tm.p95));put16(out+44,sat16(tm.p99));put16(out+46,sat16(tm.gaps));
    put32(out+48,tm.maxDt);
    put16(out+52,uint16_t(m.flags|((r.full||r.count>maxFileSegs)?4:0)));put16(out+54,n);
    out[56]=uint8_t(r.lv.floorMedian);out[57]=uint8_t(r.lv.noise);out[58]=uint8_t(r.lv.onDelta);out[59]=uint8_t(r.lv.offDelta);
    put16(out+60,sat16(tm.minSegUs));put16(out+62,sat16(tm.glitchUs));put16(out+64,sat16(tm.gapUs));
    out[66]=d.status;out[67]=d.why;out[68]=d.frames;out[69]=d.len;
    memcpy(out+72,d.data,4);
    put32(out+76,0);
    for(uint32_t i=0;i<n;i++){
        uint8_t *p=out+headerBytes+8*i;
        put32(p,r.seg[i].dur);p[4]=r.seg[i].state;p[5]=r.seg[i].flags;p[6]=r.seg[i].snr;
        p[7]=uint8_t(r.seg[i].samples>255?255:r.seg[i].samples);
    }
    const uint32_t size=headerBytes+8*n;
    put32(out+size,crc32(out,size));
    return size+4;
}
enum : uint8_t {FileOk=0,FileShort,FileMagic,FileVersion,FileLength,FileCrc,FileValue};
inline const char *fileText(uint8_t e){   // PC tests and later file viewer
    static const char *t[]={"OK","zu kurz","kein LSOK","Version","Länge falsch","Prüfsumme falsch","Wert ungültig"};
    return e<=FileValue?t[e]:"?";
}
struct Parsed {Meta meta;uint32_t windowUs=0,count=0,samples=0,valid=0,errors=0,rateHz=0,maxDt=0;
               uint16_t p50=0,p95=0,p99=0,gaps=0,minSegUs=0;Decode dec;const uint8_t *segs=nullptr;};
// Validates everything before trusting any field. Segment i: dur=get32(segs+8i), state=segs[8i+4] ...
static uint8_t parse(const uint8_t *p,uint32_t size,Parsed &o){
    if(size<headerBytes+4)return FileShort;
    if(memcmp(p,"LSOK",4))return FileMagic;
    if(get16(p+4)!=fileVersion || get16(p+6)!=headerBytes)return FileVersion;
    const uint32_t n=get16(p+54);
    if(n>maxFileSegs || size!=headerBytes+8*n+4)return FileLength;
    if(crc32(p,size-4)!=get32(p+size-4))return FileCrc;
    o.meta.freqHz=get32(p+8);o.meta.modem=p[16];o.meta.antenna=p[17];o.meta.rxBw100Hz=uint16_t(get16(p+18));
    o.meta.flags=uint16_t(get16(p+52));
    o.windowUs=get32(p+20);o.samples=get32(p+24);o.valid=get32(p+28);o.errors=get32(p+32);o.rateHz=get32(p+36);
    o.p50=uint16_t(get16(p+40));o.p95=uint16_t(get16(p+42));o.p99=uint16_t(get16(p+44));o.gaps=uint16_t(get16(p+46));
    o.maxDt=get32(p+48);o.minSegUs=uint16_t(get16(p+60));
    o.dec.status=p[66];o.dec.why=p[67];o.dec.frames=p[68];o.dec.len=p[69];memcpy(o.dec.data,p+72,4);
    o.count=n;o.segs=p+headerBytes;
    if(get32(p+12)!=1000 || o.meta.freqHz<150000000u || o.meta.freqHz>960000000u || o.dec.len>4 ||
       o.dec.status>DecUnclear || o.valid>o.samples || o.errors>o.samples)return FileValue;
    uint64_t sum=0;
    for(uint32_t i=0;i<n;i++){
        const uint8_t *s=o.segs+8*i;
        if(s[4]>Gap || (s[5]&~63))return FileValue;
        sum+=get32(s);
    }
    if(sum>uint64_t(o.windowUs)+1000000ULL)return FileValue;
    return FileOk;
}
// Rebuilds the segment list of a parsed file (for compare and offline decode).
inline uint32_t segments(const Parsed &o,Seg *out,uint32_t cap){
    uint32_t start=0,n=o.count<cap?o.count:cap;
    for(uint32_t i=0;i<n;i++){
        const uint8_t *s=o.segs+8*i;
        out[i]=Seg{start,get32(s),s[4],s[5],s[6],s[7]};
        start+=out[i].dur;
    }
    return n;
}
} // namespace UltraOok
