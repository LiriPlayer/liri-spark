// liri10: read-only check of a saved .ook file (LSOK v1) for the viewer. Pure C++ (no Arduino),
// identical on the watch and in the PC tests. Uses UltraOok::parse, segments and decode.
// Nothing here writes a file or hands data to any transmit path.
#pragma once
#include "ultra_ook.h"

namespace UltraOokView {
using namespace UltraOok;

constexpr uint32_t minFileBytes=headerBytes+4;
constexpr uint32_t maxFileBytes=headerBytes+maxFileSegs*8+4;   // 32 852 B for LSOK v1
constexpr uint32_t maxWindowUs=maxBlocks*blockUs;              // 5.12 s, longest window the analysis supports

// Contradictions that a valid CRC cannot exclude (file written by a faulty or foreign program).
enum : uint8_t {MetaOk=0,MetaCount,MetaRate,MetaWindow,MetaIntervals,MetaLimits,MetaFlags,MetaSegments,MetaResult,MetaProfile};
inline const char *metaText(uint8_t m){
    static const char *t[]={"OK","Zähler widersprüchlich","Rate widersprüchlich","Messdauer ungültig",
                            "Abstände widersprüchlich","Grenzwerte widersprüchlich","Flags widersprüchlich",
                            "Segmente widersprüchlich","Ergebnis widersprüchlich","Profil unbekannt"};
    return m<=MetaProfile?t[m]:"?";
}
// Plain-language reason for "Unklar" (decoder reason codes).
inline const char *whyLong(uint8_t why){
    switch(why){
        case WhyOk:return "LSO1 erkannt";
        case WhyNoSync:return "kein LSO1-Startimpuls";
        case WhyTiming:return "Impulszeiten passen nicht";
        case WhyLength:return "falsche Bitzahl";
        case WhyCrc:return "Prüfsumme falsch";
        case WhyGap:return "Messlücke im Rahmen";
        case WhyTrunc:return "Rahmen abgeschnitten";
        case WhyAmbiguous:return "verschiedene Rahmen";
        default:return "keine Impulse";
    }
}

struct Review {
    uint8_t file=FileOk,meta=MetaOk;
    Parsed o;
    Decode fresh;           // decoded again from the stored segments
    bool same=false;        // stored result == fresh result (status, reason, frames, bytes)
    uint32_t on=0,off=0,gap=0,shortOn=0,sum=0;
    uint16_t gapLimit=0,glitch=0;
    bool ok()const{return file==FileOk && meta==MetaOk;}
    bool incomplete()const{return (o.meta.flags&7)!=0;}
};

static inline uint16_t sat(uint32_t v){return uint16_t(v>65535?65535:v);}

// Checks size, format (parse), metadata and segments, rebuilds the segments into work (cap entries)
// and decodes them again. work must hold maxFileSegs entries. Returns true when the file is usable.
static bool check(const uint8_t *p,uint32_t size,Seg *work,uint32_t cap,Review &r){
    r=Review{};
    if(size<minFileBytes){r.file=FileShort;return false;}
    if(size>maxFileBytes){r.file=FileLength;return false;}
    r.file=parse(p,size,r.o);
    if(r.file!=FileOk)return false;
    const Parsed &o=r.o;
    const uint32_t gl=get16(p+62),gu=get16(p+64);
    r.glitch=uint16_t(gl);r.gapLimit=uint16_t(gu);
    auto fail=[&](uint8_t m){r.meta=m;return false;};
    if(o.meta.modem!=1 || o.meta.antenna>1 || o.meta.rxBw100Hz==0)return fail(MetaProfile);
    if(!o.samples || o.valid+o.errors!=o.samples)return fail(MetaCount);
    if(!o.windowUs || o.windowUs>maxWindowUs)return fail(MetaWindow);
    const uint64_t rate=uint64_t(o.valid)*1000000ULL/o.windowUs;
    if(o.rateHz!=rate)return fail(MetaRate);
    if(o.valid>1){
        const uint32_t mx=o.maxDt>65535?65535:o.maxDt;
        if(!(o.p50<=o.p95 && o.p95<=o.p99 && o.p99<=mx) || o.maxDt>o.windowUs)return fail(MetaIntervals);
        if(o.p50<65535 && o.p99<65535){
            uint32_t seg=30;
            if(5u*o.p50>seg)seg=5u*o.p50;
            if(2u*o.p99>seg)seg=2u*o.p99;
            if(o.minSegUs!=sat(seg))return fail(MetaLimits);
        }
    }
    if(gu!=o.minSegUs || gl!=o.minSegUs/2u)return fail(MetaLimits);
    const uint16_t fl=o.meta.flags;
    if((fl&~7u) || ((fl&4) && o.count!=maxFileSegs))return fail(MetaFlags);
    // Stored result must be self-consistent.
    const Decode &d=o.dec;
    if(d.status==DecOk){
        if(d.why!=WhyOk || d.len!=4 || !d.frames || crc8(d.data,3)!=d.data[3])return fail(MetaResult);
    }else{
        if(d.why==WhyOk || d.why>WhyNone || d.len || d.data[0]|d.data[1]|d.data[2]|d.data[3])return fail(MetaResult);
        if(d.status==DecNone && o.count)return fail(MetaResult);
        if(d.status==DecUnclear && !o.count)return fail(MetaResult);
    }
    if(cap<o.count)return fail(MetaSegments);
    const uint32_t n=segments(o,work,cap);
    uint64_t sum=0;
    for(uint32_t i=0;i<n;i++){
        const Seg &s=work[i];
        sum+=s.dur;
        if(s.state==Gap){
            ++r.gap;
            if(s.flags || !s.dur || i==0)return fail(MetaSegments);
        }else if(s.state==On){++r.on;if(s.flags&Short)++r.shortOn;}
        else ++r.off;
        if(s.dur>o.windowUs)return fail(MetaSegments);
    }
    if(sum>o.windowUs)return fail(MetaSegments);
    r.sum=uint32_t(sum);
    if(n){
        if(!(work[0].flags&TruncStart))return fail(MetaSegments);
        if(!(fl&4) && !(work[n-1].flags&TruncEnd))return fail(MetaSegments);
        // Every gap between valid samples is a gap segment; read errors may add more.
        if(!(fl&4) && o.gaps<65535 && (r.gap<o.gaps || r.gap>uint32_t(o.gaps)+o.errors))return fail(MetaSegments);
    }
    // Decode again from the segments alone and compare with the stored result.
    Result res;res.seg=work;res.count=n;res.cap=cap;
    r.fresh=decode(res);
    r.same=r.fresh.status==d.status && r.fresh.why==d.why && r.fresh.frames==d.frames && !memcmp(r.fresh.data,d.data,4);
    return true;
}
} // namespace UltraOokView
