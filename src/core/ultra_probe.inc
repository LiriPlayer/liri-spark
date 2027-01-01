// 24.12.2026 · Etappe 0 «Sub-GHz-Aufnahme neu»: diagnostic probe over USB, no screen, no SD.
//   nav "probe:cap;f=868300;bw=1562;hz=16;m=2;boost=0;det=0;ms=3000;thr=-80;r=089B:14+..."
//       samples GetRssiInst on core 0, then dumps the part above thr as base64 (see dump()).
//       hop=-184;every=20000;stay=300;hm=0: every 20 ms for 300 µs on f+hop kHz (E4: how fast does the receiver
//       change its frequency inside a signal?). hm: 0 = register 088B, 1 = SetRfFrequency.
//   nav "probe:tx;f=868300;k=0;br=2400;dev=47600;n=200;p=-9"
//       k: 0 = FSK by SetRfFrequency in carrier mode, 1 = GFSK packet, 2 = OOK, 3 = FSK by register.
//       Bits = PRBS7 (own test pattern, seed 0x5A), any frequency in 150–960 MHz.
#include <soc/spi_struct.h>
#include <soc/gpio_struct.h>
namespace UltraProbe {
static long arg(const String &s,const char *key,long def){
    const String k=String(";")+key+"=";
    const int i=s.indexOf(k);
    return i<0?def:s.substring(i+k.length()).toInt();
}
static inline uint32_t cyc(){return esp_cpu_get_cycle_count();}
struct Cap {
    uint16_t *dt=nullptr;uint8_t *raw=nullptr;     // dt = 1/16 µs since the previous sample
    uint32_t cap=0,n=0,fails=0,ms=0,busyMax=0;
    int method=0,hz=10,paceTicks=0;
    volatile bool done=false;
    int cs=-1,busy=-1;SPIClass *bus=nullptr;
    uint8_t tune[2][8]={};int tuneLen=0;uint32_t every=0,stay=0;   // hop: [0] home, [1] away
    static constexpr int maxHops=400;
    struct Hop{uint32_t away,home;} *hops=nullptr;int nHops=0;     // sample index before each change
};
static void sampler(void *p){
    Cap &c=*static_cast<Cap*>(p);
    const uint32_t mhz=getCpuFrequencyMhz(),div=mhz/16;   // 240 MHz -> 15 cycles per 1/16 µs
    const SPISettings cfg(uint32_t(c.hz)*1000000,MSBFIRST,SPI_MODE0);
    uint8_t tx[4]={RADIOLIB_SX126X_CMD_GET_RSSI_INST,0,0,0},rx[4];
    volatile spi_dev_t *dev=*reinterpret_cast<volatile spi_dev_t**>(c.bus->bus());   // first member of spi_t
    const uint32_t csBit=1u<<(c.cs&31),busyBit=1u<<(c.busy&31);
    volatile uint32_t *set=c.cs<32?&GPIO.out_w1ts:&GPIO.out1_w1ts.val,*clr=c.cs<32?&GPIO.out_w1tc:&GPIO.out1_w1tc.val;
    volatile uint32_t *in=c.busy<32?&GPIO.in:&GPIO.in1.val;
    c.bus->beginTransaction(cfg);
    if(c.method==2){dev->ms_dlen.ms_data_bitlen=23;}
    uint32_t last=cyc(),acc=0;
    const int64_t end=esp_timer_get_time()+int64_t(c.ms)*1000;
    int64_t hopAt=esp_timer_get_time()+c.every;bool away=false;
    auto retune=[&](int k){
        int spin=0;while((*in&busyBit) && ++spin<20000){}
        uint32_t w[2];memcpy(w,c.tune[k],8);
        dev->ms_dlen.ms_data_bitlen=uint32_t(c.tuneLen)*8-1;
        *clr=csBit;
        dev->data_buf[0]=w[0];dev->data_buf[1]=w[1];
        dev->cmd.update=1;while(dev->cmd.update){}
        dev->cmd.usr=1;while(dev->cmd.usr){}
        *set=csBit;
        dev->ms_dlen.ms_data_bitlen=23;
        const uint32_t t=cyc();while(cyc()-t<mhz){}      // BUSY rises up to 600 ns after NSS
    };
    while(c.n<c.cap){
        if(c.hops && c.method==2){
            const int64_t us=esp_timer_get_time();
            if(us>=hopAt){
                if(!away && c.nHops<Cap::maxHops){c.hops[c.nHops].away=c.n;retune(1);away=true;hopAt=us+c.stay;}
                else if(away){c.hops[c.nHops++].home=c.n;retune(0);away=false;hopAt=us+c.every;}
            }
        }
        if(!(c.n&255) && esp_timer_get_time()>=end)break;
        int spin=0;
        while((*in&busyBit) && ++spin<20000){}
        if(c.paceTicks)while(cyc()-last<uint32_t(c.paceTicks)){}
        const uint32_t now=cyc();
        uint8_t v=0;
        if(spin<20000){
            *clr=csBit;
            if(c.method==2){
                dev->data_buf[0]=RADIOLIB_SX126X_CMD_GET_RSSI_INST;
                dev->cmd.update=1;while(dev->cmd.update){}
                dev->cmd.usr=1;while(dev->cmd.usr){}
                const uint32_t w=dev->data_buf[0];
                rx[1]=uint8_t(w>>8);rx[2]=uint8_t(w>>16);
            }else c.bus->transferBytes(tx,rx,3);
            *set=csBit;
            if(((rx[1]>>4)&7)==5)v=rx[2];
        }
        if(!v)++c.fails;
        const uint32_t d=now-last+acc;const uint32_t t=d/div;acc=d-t*div;last=now;
        c.dt[c.n]=uint16_t(t>65535?65535:t);c.raw[c.n]=v;++c.n;
    }
    if(away)retune(0);
    c.bus->endTransaction();
    c.done=true;vTaskDelete(nullptr);
}
static const char b64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void put64(const uint8_t *p,size_t n){
    char o[1032];
    for(size_t i=0;i<n;i+=768){
        const size_t k=min<size_t>(768,n-i);size_t w=0;
        for(size_t j=0;j<k;j+=3){
            const uint32_t v=uint32_t(p[i+j])<<16|(j+1<k?uint32_t(p[i+j+1])<<8:0)|(j+2<k?p[i+j+2]:0);
            o[w++]=b64[v>>18];o[w++]=b64[v>>12&63];o[w++]=j+1<k?b64[v>>6&63]:'=';o[w++]=j+2<k?b64[v&63]:'=';
        }
        o[w++]='\n';
        size_t s=0;
        for(int tries=0;s<w && tries<400;++tries){const size_t q=Serial.write(reinterpret_cast<uint8_t*>(o)+s,w-s);s+=q;if(!q)delay(2);}
    }
}
static void dump(const Cap &c,int thrDbm){
    uint32_t a=0,b=c.n;
    if(thrDbm>-200){
        const uint8_t lim=uint8_t(-2*thrDbm);
        while(a<c.n && !(c.raw[a] && c.raw[a]<=lim))++a;
        while(b>a && !(c.raw[b-1] && c.raw[b-1]<=lim))--b;
        if(a>=b){Serial.println("[PROBE] empty");return;}
        for(uint32_t t=0;a && t<16*20000;--a)t+=c.dt[a];     // 20 ms margin on both sides
        for(uint32_t t=0;b<c.n && t<16*20000;++b)t+=c.dt[b];
    }
    const uint32_t n=b-a;
    uint32_t crc=UltraOok::crc32(reinterpret_cast<const uint8_t*>(c.dt+a),n*2);
    crc=UltraOok::crc32(c.raw+a,n,crc);
    Serial.printf("[PROBE] dump n=%lu first=%lu crc=%08lX\n",(unsigned long)n,(unsigned long)a,(unsigned long)crc);
    put64(reinterpret_cast<const uint8_t*>(c.dt+a),n*2);
    Serial.println("[PROBE] raw");
    put64(c.raw+a,n);
    Serial.println("[PROBE] end");
}
static const char *setup(SX1262 &radio,const String &s,float &mhz){
    ConfigFSK_t cfg;
    mhz=arg(s,"f",868300)/1000.0f;
    cfg.frequency=mhz;cfg.bitRate=arg(s,"br",4800)/1000.0f;cfg.frequencyDeviation=arg(s,"dev",5000)/1000.0f;
    cfg.receiverBandwidth=arg(s,"bw",1562)/10.0f;cfg.preambleLength=16;cfg.power=-9;
    const int rc=radio.beginFSK(cfg);
    if(rc!=RADIOLIB_ERR_NONE){Serial.printf("[PROBE] beginFSK rc=%d\n",rc);return "beginFSK";}
    return nullptr;
}
static void registers(Module &mod,const String &s){
    int i=s.indexOf(";r=");
    if(i<0)return;
    for(i+=3;i+7<=int(s.length());i+=8){                     // AAAA:VV+AAAA:VV
        const uint16_t a=uint16_t(strtoul(s.substring(i,i+4).c_str(),nullptr,16));
        const uint8_t v=uint8_t(strtoul(s.substring(i+5,i+7).c_str(),nullptr,16));
        const uint8_t rd[]={RADIOLIB_SX126X_CMD_READ_REGISTER,uint8_t(a>>8),uint8_t(a)};
        const uint8_t wr[]={RADIOLIB_SX126X_CMD_WRITE_REGISTER,uint8_t(a>>8),uint8_t(a)};
        uint8_t old=0;
        mod.SPIreadStream(rd,3,&old,1);
        mod.SPIwriteStream(wr,3,&v,1);
        Serial.printf("[PROBE] reg %04X %02X->%02X\n",a,old,v);
        if(i+7>=int(s.length()) || s[i+7]!='+')break;
    }
}
static const char *cap(Module &mod,SX1262 &radio,const String &s){
    float mhz=0;
    if(const char *e=setup(radio,s,mhz))return e;
    if(!arg(s,"det",0)){radio.setCRC(0);radio.setSyncWord(nullptr,0);}   // packet engine idle
    if(radio.setRxBoostedGainMode(arg(s,"boost",0)!=0,false)!=RADIOLIB_ERR_NONE)return "Gain";
    registers(mod,s);
    Cap c;
    c.ms=arg(s,"ms",3000);c.method=arg(s,"m",2);c.hz=arg(s,"hz",16);
    c.paceTicks=arg(s,"pace",0)*int(getCpuFrequencyMhz())/10;   // tenths of µs between samples
    c.cap=min<uint32_t>(1200000,c.ms*260);
    void *mem=heap_caps_malloc(size_t(c.cap)*3,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!mem)return "RAM fehlt";
    struct Free{void *p;~Free(){free(p);}}release{mem};
    c.dt=static_cast<uint16_t*>(mem);c.raw=reinterpret_cast<uint8_t*>(c.dt+c.cap);
    c.cs=bruceConfigPins.LoRa_bus.cs;c.busy=getLoraBusyPin();c.bus=UltraMeter::meterBus;
    const long hop=arg(s,"hop",0);
    struct FreeHops{Cap &c;~FreeHops(){free(c.hops);}}freeHops{c};
    if(hop){
        c.hops=static_cast<Cap::Hop*>(calloc(Cap::maxHops,sizeof(Cap::Hop)));
        if(!c.hops)return "RAM fehlt";
        c.every=uint32_t(max(1000L,arg(s,"every",20000)));c.stay=uint32_t(max(20L,arg(s,"stay",300)));
        const bool cmd=arg(s,"hm",0)==1;
        for(int k=0;k<2;++k){
            const uint32_t frf=uint32_t((uint64_t(arg(s,"f",868300)+(k?hop:0))*1000ULL<<25)/32000000ULL);
            uint8_t *t=c.tune[k];int i=0;
            if(cmd)t[i++]=0x86;else{t[i++]=RADIOLIB_SX126X_CMD_WRITE_REGISTER;t[i++]=0x08;t[i++]=0x8B;}
            for(int b=24;b>=0;b-=8)t[i++]=uint8_t(frf>>b);
            c.tuneLen=i;
        }
    }
    if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "RX";
    delay(20);
    Serial.println("[PROBE] listening");
    if(xTaskCreatePinnedToCore(sampler,"Probe",4096,&c,3,nullptr,0)!=pdPASS)return "Task";
    while(!c.done)delay(5);
    uint64_t us=0;uint32_t dmax=0;
    for(uint32_t i=1;i<c.n;++i){us+=c.dt[i];if(c.dt[i]>dmax)dmax=c.dt[i];}
    us/=16;
    static uint32_t h[256];memset(h,0,sizeof(h));
    for(uint32_t i=0;i<c.n;++i)++h[c.raw[i]];
    uint32_t sum=0;int med=0;for(int i=1;i<256;++i){sum+=h[i];if(sum*2>=c.n-h[0]){med=i;break;}}
    int best=1;while(best<255 && !h[best])++best;
    Serial.printf("[PROBE] n=%lu us=%llu rate=%lu maxUs=%lu fails=%lu median=-%d.%d best=-%d.%d\n",(unsigned long)c.n,
        (unsigned long long)us,(unsigned long)(us?uint64_t(c.n)*1000000/us:0),(unsigned long)(dmax/16),(unsigned long)c.fails,
        med/2,med%2*5,best/2,best%2*5);
    if(c.hops){
        Serial.printf("[PROBE] hops=%d",c.nHops);
        for(int i=0;i<c.nHops;++i)Serial.printf(" %lu:%lu",(unsigned long)c.hops[i].away,(unsigned long)c.hops[i].home);
        Serial.println();
    }
    if(arg(s,"dump",1))dump(c,arg(s,"thr",-80));
    return nullptr;
}
static void usb(String s){
    s=";"+s;
    const char *res="Funk belegt";   // stays when withRadio() refuses
    if(s.startsWith(";tx")){Serial.println("[PROBE] receive only");return;}
    UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char*{
        res=cap(mod,radio,s);
        return nullptr;
    });
    Serial.printf("[PROBE] result=%s\n",res?res:"ok");
}
} // namespace UltraProbe
void ultraProbeUsb(const String &s){UltraProbe::usb(s);}
