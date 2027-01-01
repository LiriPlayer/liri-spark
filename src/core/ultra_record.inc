// Included by UltraMeter. A complete block is one screen. Raw=0 means a gap.
// All multibyte fields are little endian on ESP32-S3. No packet bytes on disk.
enum Kind : uint8_t { Level=0, LoRaFrame=1, TestFrame=2, InvalidFrame=3, FskFrame=4 };
static const char *kindName(uint8_t k){
    switch(k & 0x7f){
    case FskFrame:return "FSK";
    case LoRaFrame:return "LoRa";
    case TestFrame:return "TW14";
    case InvalidFrame:return "Fehler";
    default:return "Unklar";
    }
}
struct Block {
    uint8_t magic[4]={'T','W','R',3};
    uint32_t index=0;
    uint8_t channel=0,usb=0,pre=0,count=0,final=0,second=0;
    uint8_t raw[columns]={},kind[columns]={};
    uint8_t hour=255,minute=255;
    // TWR3: 241 samples at 1 ms. TWR4: 241 OOK columns at 100 ms.
    uint8_t frequency[4]={};
    uint16_t checksum=0;
    int khz() const {
        if(magic[3]==1)return channel<3 ? 868100+200*channel : 0;
        uint32_t hz;
        memcpy(&hz,frequency,4);
        return hz%1000 ? 0 : int(hz/1000);
    }
    int width() const {return magic[3]<=2?121:columns;}
    size_t stride() const {return magic[3]==1?260:magic[3]==2?264:sizeof(Block);}
    bool valid(uint32_t expected) const {
        if(memcmp(magic,"TWR",3) || (magic[3]<1 || magic[3]>4) || index!=expected ||
           (magic[3]>=2 && channel!=255) || !inBand(khz()) || usb>1 || pre>=width() ||
           !count || count>width() || final>1 || (!final && count!=width()) || second>=60 ||
           ((hour!=255 || minute!=255) && (hour>23 || minute>59))) return false;
        for(int i=0;i<count;i++) if((kind[i]&127)>FskFrame || (!raw[i] && kind[i])) return false;
        return true;
    }
};
static_assert(sizeof(Block)==504 && offsetof(Block,frequency)==498 && offsetof(Block,checksum)==502,"TWR layout");
static bool readBlock(File &f,uint32_t page,Block &b){
    uint8_t magic[4];
    if(!f.seek(0) || f.read(magic,4)!=4 || memcmp(magic,"TWR",3) ||
       (magic[3]<1 || magic[3]>4))return false;
    const size_t n=magic[3]==1?260:magic[3]==2?264:sizeof(Block);
    b=Block{};
    if(page>=f.size()/n || !f.seek(page*n) || f.read(reinterpret_cast<uint8_t*>(&b),n)!=n ||
       b.magic[3]!=magic[3])return false;
    // Check the original bytes before expanding legacy 121-column pages.
    auto *wire=reinterpret_cast<uint8_t*>(&b);
    uint16_t crc;
    memcpy(&crc,wire+n-2,2);
    if(crc!=UltraPacket::crc16(wire,n-2))return false;
    if(n<sizeof(Block)){
        if(n==264)memcpy(b.frequency,wire+258,4);
        b.hour=wire[256];b.minute=wire[257];
        memmove(b.kind,wire+135,121);
        memset(b.raw+121,0,columns-121);
        b.checksum=crc;
    }
    return b.valid(page);
}
static bool makeFolder(const char *s){return SD.exists(s) || SD.mkdir(s);}
// liri22 · all recordings (Live .rssi, Impulse .ook/.sub) go to /SubGHz/Aufnahmen/<NNN TT.MM>/.
static bool recClock(tm &date){
    date=ultraLocal(_rtc.getTimeStruct());
    return date.tm_year>=124 && date.tm_year<200 && date.tm_mon>=0 && date.tm_mon<12 &&
        date.tm_mday>=1 && date.tm_mday<=31 && date.tm_hour>=0 && date.tm_hour<24 &&
        date.tm_min>=0 && date.tm_min<60 && date.tm_sec>=0 && date.tm_sec<60;
}
// The Frequenzfinder has its own place (user 30.12.2026).
static const char *const finderRoot="/SubGHz/Frequenzfinder";
static const char *recFolder(char *out,size_t n,const tm &date,bool clock,const char *root="/SubGHz/Aufnahmen"){
    if(!makeFolder("/SubGHz") || !makeFolder(root))return "SD Ordner fehlt";
    UltraRecDir::Pick pick;
    File d=SD.open(root);
    if(!d || !d.isDirectory())return "SD Ordner fehlt";
    for(File e=d.openNextFile();e;e=d.openNextFile()){
        if(e.isDirectory()){const char *nm=e.name();const char *leaf=strrchr(nm,'/');pick.see(leaf?leaf+1:nm);}
        e.close();
    }
    d.close();
    char leaf[40];
    if(!pick.choose(clock,date.tm_mday,date.tm_mon+1,leaf,sizeof(leaf)))return "999 Ordner voll";
    snprintf(out,n,"%s/%s",root,leaf);
    if(!makeFolder(out))return "SD Ordner fehlt";
    return nullptr;
}
static bool emptyFolder(const char *path){
    File d=SD.open(path);
    if(!d || !d.isDirectory()){if(d)d.close();return false;}
    File e=d.openNextFile();
    const bool none=!e;
    if(e)e.close();
    d.close();
    return none;
}
// 28.12.2026: one folder per recording, "<folder>/<MHz>_<HHMM>[_i]/<MHz>_<HHMM>[_i]". The name is free when
// neither the folder (an empty one left by a failed save is used again) nor an old loose file has it.
static const char *recBase(char *out,size_t n,const char *folder,int khz,const tm &date,bool clock,
                           const char *const *exts,int count,int place=0){
    char shared[80];
    if(place){
        snprintf(shared,sizeof(shared),"%s/%s",folder,MHz(place,'.').text);
        if(!makeFolder(shared))return "SD Ordner fehlt";
        folder=shared;
    }
    // Also while the tool is being stopped: a finished recording is saved then, too.
    // Finder: many files of one minute in one folder, 8 look-ups for each name taken (measured 198 -> 294 ms after
    // 10 files): goes on behind the last one it gave out.
    static char lastName[96]="";static unsigned lastI=0;
    unsigned from=1;
    if(place){
        char b[24];UltraRecDir::base(b,sizeof(b),MHz(khz,'.').text,clock,date.tm_hour,date.tm_min,1);
        snprintf(out,n,"%s/%s",folder,b);
        if(!strcmp(out,lastName) && lastI<900)from=lastI+1;
        else{strlcpy(lastName,out,sizeof(lastName));lastI=0;}
    }
    for(unsigned i=from;i<=999;++i){
        char b[24];
        UltraRecDir::base(b,sizeof(b),MHz(khz,'.').text,clock,date.tm_hour,date.tm_min,i);
        snprintf(out,n,"%s/%s",folder,b);
        bool used=false;
        for(int k=0;k<count && !used;++k){
            char p[112];
            snprintf(p,sizeof(p),"%s%s",out,exts[k]);used=SD.exists(p);
            snprintf(p,sizeof(p),"%s%stmp",out,exts[k]);used=used || SD.exists(p);
        }
        if(used)continue;
        if(place){lastI=i;return nullptr;}
        if(SD.exists(out) && !emptyFolder(out))continue;
        if(!makeFolder(out))return "SD Ordner fehlt";
        snprintf(out,n,"%s/%s/%s",folder,b,b);
        return nullptr;
    }
    return "Name belegt";
}
static bool lowBattery(){int percent=getBattery();return percent>0 && percent<=5;}
struct Recorder {
    Block block;
    bool active=false;
    char path[112]={};
    uint32_t started=0,last=0;
    // The caller serialises all SD operations with radio commands.
    bool flush(bool final){
        block.final=final;
        block.checksum=UltraPacket::crc16(reinterpret_cast<const uint8_t*>(&block),sizeof(block)-2);
        const size_t offset=block.index*sizeof(block);
        File out=SD.open(path,FILE_APPEND);
        if(!out || out.size()!=offset) return false;
        const bool written=out.write(reinterpret_cast<const uint8_t*>(&block),sizeof(block))==sizeof(block);
        out.close();
        if(!written)return false;
        File f=SD.open(path,FILE_READ);
        Block b;
        if(!f || f.size()!=offset+sizeof(block) || !readBlock(f,block.index,b) ||
           memcmp(&block,&b,sizeof(b)))return false;
        f.close();
        ++block.index;block.count=0;
        memset(block.raw,0,sizeof(block.raw));memset(block.kind,0,sizeof(block.kind));
        return true;
    }
    const char *begin(const Trace &trace,int selected,bool usb,uint32_t now,bool ook){
        if(!inBand(selected))return "Kanalfehler";
        if(!trace.at(0))return "Noch kein Pegel";
        if(!sdcardMounted)return "SD fehlt";
        if(lowBattery())return "Akku schwach";
        if(SD.totalBytes()<=SD.usedBytes()+65536ULL)return "SD voll";
        tm date;
        const bool clock=recClock(date);
        char folder[64];
        if(const char *e=recFolder(folder,sizeof(folder),date,clock))return e;
        static const char *const exts[]={".rssi"};
        char base[96];
        if(const char *e=recBase(base,sizeof(base),folder,selected,date,clock,exts,1))return e;
        snprintf(path,sizeof(path),"%s.rssi",base);
        File file=SD.open(path,FILE_APPEND);
        if(!file || file.size())return "SD Fehler";
        file.close();
        block=Block{};
        block.magic[3]=ook?4:3;
        const uint32_t hz=selected*1000U;
        memcpy(block.frequency,&hz,4);
        block.channel=255;block.usb=usb;
        block.second=clock?date.tm_sec:0;
        if(clock){block.hour=date.tm_hour;block.minute=date.tm_min;}
        // The caller starts a new trace at the tap. Never import earlier buckets.
        block.pre=0;
        block.raw[0]=trace.at(0);block.kind[0]=trace.kindAt(0);block.count=1;
        last=trace.bucket;started=now;active=true;
        Serial.printf("[LiveSD] start %s pre=%u\n",path,unsigned(block.pre));
        return nullptr;
    }
    bool full()const{return block.count==columns;}
    const char *checkpoint(){
        if(lowBattery())return "Akku schwach";
        if(!flush(false))return "SD Schreibfehler";
        return nullptr;
    }
    const char *append(const Trace &trace){
        // Bounded recovery even on an extremely slow or failing card.
        const uint32_t gap=trace.bucket-last;
        // Preserve the original 60 s recovery window at either recording resolution.
        if(!gap || gap>60000u/(block.magic[3]==4?100u:period))return "Messpause";
        if(block.index>=1000000)return "Dateigrenze";
        for(uint32_t n=gap;n>0;--n){
            if(full()){
                const char *err=checkpoint();
                if(err)return err;
            }
            block.raw[block.count]=n==1?trace.at(0):0;
            block.kind[block.count++]=n==1?trace.kindAt(0):0;
        }
        last=trace.bucket;
        return nullptr;
    }
    bool finish(bool clean){
        if(!active)return true;
        active=false;
        const bool ok=clean && flush(true);
        Serial.printf("[LiveSD] %s %s blocks=%lu\n",ok?"saved":"partial",path,(unsigned long)block.index);
        return ok;
    }
};
