// Inside UltraMeter. Frequencies are integer kHz on the UI and in RAM.
struct Favourites {
    static constexpr int capacity=18;
    struct Data {
        uint32_t tag=0x31465154,seq=0;
        int freq[capacity]={868100,868300,868500,433920,867100,867300,867500,867700,867900,868800,869525};
        uint16_t count=11,crc=0;
        uint16_t sum() const {return UltraPacket::crc16(reinterpret_cast<const uint8_t*>(this),offsetof(Data,crc));}
        bool valid() const {
            if(tag!=0x31465154 || !count || count>capacity || crc!=sum())return false;
            for(int i=0;i<count;i++){
                if(!inBand(freq[i]))return false;
                for(int j=0;j<i;j++)if(freq[i]==freq[j])return false;
            }
            return true;
        }
    } data;
    int slot=-1;
    bool damaged=false;
    static const char *path(int i){return i?"/SubGHz/FreqB.dat":"/SubGHz/FreqA.dat";}
    static bool readSlot(int i,Data &d){
        File f=SD.open(path(i),FILE_READ);
        return f && !f.isDirectory() && f.size()==sizeof(d) &&
            f.read(reinterpret_cast<uint8_t*>(&d),sizeof(d))==sizeof(d) && d.valid();
    }
    void load(){
        if(!sdcardMounted)return;
        for(int i=0;i<2;i++){
            if(!SD.exists(path(i)))continue;
            Data d;
            if(!readSlot(i,d)){damaged=true;continue;}
            if(slot<0 || int32_t(d.seq-data.seq)>0){data=d;slot=i;}
        }
        Serial.printf("[Tune] favourites=%u slot=%d damaged=%d\n",unsigned(data.count),slot,int(damaged));
    }
    int find(int khz)const{
        for(int i=0;i<data.count;i++)if(data.freq[i]==khz)return i;
        return -1;
    }
    const char *toggle(int khz){
        if(!inBand(khz))return "150 - 960 MHz";
        Data next=data;
        int at=find(khz);
        if(at<0){
            if(next.count==capacity)return "Liste voll";
            next.freq[next.count++]=khz;
        }else{
            if(next.count==1)return "Letzter Favorit";
            for(int i=at;i+1<next.count;i++)next.freq[i]=next.freq[i+1];
            next.freq[--next.count]=0;
        }
        if(!sdcardMounted)return "SD fehlt";
        if(!makeFolder("/SubGHz"))return "SD Fehler";
        ++next.seq;next.crc=next.sum();
        // Never modify the last known good copy.
        int dest=slot==0?1:0;
        if(SD.exists(path(dest))){
            File old=SD.open(path(dest),FILE_READ);
            uint32_t tag=0;
            if(!old || old.isDirectory() || old.read(reinterpret_cast<uint8_t*>(&tag),4)!=4 ||
               tag!=next.tag)return "SD prüfen";
            old.close();
            if(!SD.remove(path(dest)))return "SD Fehler";
        }
        File f=SD.open(path(dest),FILE_WRITE);
        if(!f || f.write(reinterpret_cast<const uint8_t*>(&next),sizeof(next))!=sizeof(next))return "SD Fehler";
        f.close();
        Data verify;
        if(!readSlot(dest,verify) || memcmp(&next,&verify,sizeof(next)))return "SD Fehler";
        data=next;slot=dest;damaged=false;
        Serial.printf("[Tune] favourite=%d added=%d count=%u\n",khz,int(at<0),unsigned(data.count));
        return at<0?"Gespeichert":"Entfernt";
    }
};

struct Keypad {
    int value,step=0,n=0,digits=0;
    int increment()const{return step==0?1000:step==1?100:step==2?10:1;}
    int current()const {
        if(!n)return value;
        int k=digits;
        for(int i=n;i<6;i++)k*=10;
        return n<3?0:k;
    }
    void digit(int d){
        if(n>=6){n=0;digits=0;}
        digits=digits*10+d;++n;
    }
    void adjust(int dir){
        if(inBand(current()))value=current();
        value=max(firstKHz,min(lastKHz,value+dir*increment()));
        n=digits=0;
    }
    void label(char *buf,size_t size)const{
        if(!n){snprintf(buf,size,"%s MHz",MHz(value).text);return;}
        snprintf(buf,size,"___,___ MHz");
        int k=digits;
        for(int i=n-1;i>=0;i--){buf[i+(i>=3)]='0'+k%10;k/=10;}
    }
};

struct TuneGrid {
    int w,h;
    TuneInput key;
    bool draw;
    bool button(int row,int col,int cols,const char *label,bool active=false,int rows=1)const{
        int x=34+col*w/cols,y=62+row*h,bw=w/cols-6,bh=rows*h-6;
        if(draw){
            uint16_t bg=active?SparkUI::menu().active:SparkUI::menu().surface;
            tft.fillRoundRect(x+3,y,bw,bh,15,bg);
            if(active)tft.drawRoundRect(x+3,y,bw,bh,15,radioAccent());
            ultraText(label,x+3+bw/2,y+bh/2,bw-6,active?radioAccent():SparkUI::menu().text,bg);
        }
        return key.tap && key.x>=x+3 && key.x<x+3+bw && key.y>=y && key.y<y+bh;
    }
    void text(int row,const char *msg,uint16_t colour=SparkUI::menu().text)const{
        if(draw)ultraText(msg,34+w/2,row<0?34:62+row*h+h/2-3,w-12,colour,0);
    }
};

struct Sweep {
    bool all=false,running=false;
    int count=0,best=0,last=0;
    uint8_t peak=255,raw=0;
    uint32_t started=0;
    static constexpr int total=(lastKHz-firstKHz)/100+1;
    void start(bool full){
        *this=Sweep{};all=full;running=true;started=millis();
        Serial.printf("[Tune] scan=%s\n",all?"band":"fav");
    }
    const char *sample(Module &mod,SX1262 &radio,const Favourites::Data &list){
        const int freq=all?firstKHz+count*100:list.freq[count%list.count];
        if(!inBand(freq))return "Kanalfehler";
        // Small steps never trigger RadioLib's 20 MHz jump check. Calibrate explicitly.
        float mhz=freq/1000.0f;
        if(((!all || count%40==0) && radio.calibrateImage(mhz)!=RADIOLIB_ERR_NONE) ||
            radio.setFrequency(mhz,true)!=RADIOLIB_ERR_NONE)return "Kanalfehler";
        if(radio.startReceive()!=RADIOLIB_ERR_NONE)return "Empfangsfehler";
        delay(all?4:12);
        uint8_t level=255;
        for(int i=0;i<(all?1:10);i++){
            if(i)delay(8);
            uint8_t r=0;
            if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&r,1)!=RADIOLIB_ERR_NONE || !r)return "Messfehler";
            level=min(level,r);
        }
        if(radio.standby()!=RADIOLIB_ERR_NONE)return "Funkfehler";
        last=freq;raw=level;
        if(!count || raw<peak){best=last;peak=raw;}
        ++count;
        if((all && count==total) || millis()-started>=(all?240000U:duration))running=false;
        return nullptr;
    }
    void report()const{
        Serial.printf("[Tune] points=%d last=%d best=%d raw=%u ms=%lu\n",count,last,best,
                      unsigned(peak),(unsigned long)(millis()-started));
    }
};

#include "ultra_ook.inc"

// The same function draws and hit-tests each control. Only redraw when something changes.
static int tuneScreen(const TuneGrid &g,int panel,const Keypad &edit,const Favourites &fav,
                      int page,const Sweep &sw,const char *note){
    char buf[48];
    if(g.draw){tft.fillScreen(0);ultraNavPages=1;ultraPaintNav(false,0,false);}
    else if(g.key.tap && ultraNavHit(g.key.x,g.key.y)==1)return 99;
    if(panel==editFreq){
        edit.label(buf,sizeof(buf));
        g.text(-1,note?note:buf,note?orange:radioAccent());
        const char *keys[]={"1","2","3","4","5","6","7","8","9","<","0","OK"};
        for(int i=0;i<12;i++)if(g.button(i/3,i%3,3,keys[i],i==11))return i;
        if(g.button(4,0,3,"-"))return 12;
        snprintf(buf,sizeof(buf),"%d kHz",edit.increment());
        if(g.button(4,1,3,edit.step?buf:"1 MHz",true))return 13;
        if(g.button(4,2,3,"+"))return 14;
        if(g.button(5,0,1,fav.find(edit.current())<0?"+ Favorit":"- Favorit",true))return 15;
    }else if(panel==editFav){
        snprintf(buf,sizeof(buf),"Favoriten   %d/%d",page+1,(fav.data.count+5)/6);
        g.text(-1,fav.damaged?"SD prüfen":buf,fav.damaged?orange:radioAccent());
        for(int i=0;i<6 && page*6+i<fav.data.count;++i){
            int freq=fav.data.freq[page*6+i];
            snprintf(buf,sizeof(buf),"%s MHz",MHz(freq).text);
            if(g.button(i/2,i%2,2,buf,freq==edit.value))return i;
        }
        g.text(3,"Bearbeiten via MHz",SparkUI::menu().secondary);
        if(g.button(4,0,2,"<"))return 12;
        if(g.button(4,1,2,">"))return 14;
    }else if(!sw.running && !sw.count){
        g.text(-1,"Suchlauf",radioAccent());
        if(g.button(0,0,1,"Favoriten",true))return 0;
        g.text(1,"Bis 2 min, nur Signalstärke",SparkUI::menu().secondary);
        if(g.button(2,0,1,"150 - 960 MHz",true))return 1;
        g.text(3,"Raster 100 kHz",SparkUI::menu().secondary);
        // liri9: fast OOK level capture on the current frequency.
        snprintf(buf,sizeof(buf),"Impulse   %s MHz",MHz(edit.value).text);
        if(g.button(4,0,1,buf))return 4;
    }else{
        g.text(-1,sw.all?"150 - 960 MHz":"Favoriten",radioAccent());
        if(sw.all)snprintf(buf,sizeof(buf),"%d / %d",sw.count,Sweep::total);
        else snprintf(buf,sizeof(buf),"Runde %d",1+max(0,sw.count-1)/fav.data.count);
        g.text(0,buf,SparkUI::menu().secondary);
        snprintf(buf,sizeof(buf),"%s MHz    -%d dBm",MHz(sw.last).text,(sw.raw+1)/2);
        g.text(1,sw.count?buf:"Suche ...");
        g.text(2,"Maximum",orange);
        snprintf(buf,sizeof(buf),"%s MHz    -%d dBm",MHz(sw.best).text,(sw.peak+1)/2);
        g.text(3,sw.count?buf:"...",radioAccent());
        if(g.button(4,0,1,sw.running?"Stopp":"Neu"))return 2;
        if(g.button(5,0,1,"Wählen",true))return 3;
    }
    return -1;
}

static const char *tunePanel(Module &mod,SX1262 &radio,Favourites &fav,int panel,int &selected,bool &usb,bool &modem){
    Keypad edit{selected};
    Sweep sw;
    int page=0;
    bool dirty=true;
    const char *note=nullptr;
    uint32_t lastInput=millis(),lastDraw=0;
    Serial.printf("[Tune] panel=%d kHz=%d\n",panel,selected);
    while(!ultraStopping() && !returnToMenu && (sw.running || millis()-lastInput<duration)){
        TuneInput key=meterInput();
        if(key.back){if(sw.running || sw.count){sw=Sweep{};dirty=true;lastInput=millis();continue;}break;}
        if(note && millis()-lastInput>1400){note=nullptr;dirty=true;}
        if(!ultraOverlayBusy()){
            if(dirty || (sw.running && millis()-lastDraw>=240)){
                GuitionCanvasGuard frame;
                tuneScreen({int(tftWidth)-68,(tftWidth>tftHeight?46:60),{},true},panel,edit,fav,page,sw,note);
                lastDraw=millis();dirty=false;
            }
            if(key.tap || key.dir){
                int action=tuneScreen({int(tftWidth)-68,(tftWidth>tftHeight?46:60),key,false},panel,edit,fav,page,sw,note);
                lastInput=millis();dirty=true;note=nullptr;
                if(action==99){if(sw.running || sw.count){sw=Sweep{};continue;}break;}
                if(panel==editFreq){
                    if(action>=0 && action<9)edit.digit(action+1);
                    if(action==9 && edit.n){--edit.n;edit.digits/=10;}
                    if(action==10)edit.digit(0);
                    if(action==11 || action==15){
                        if(!inBand(edit.current()))note="150 - 960 MHz";
                        else if(action==15)note=fav.toggle(edit.current());
                        else {selected=edit.current();break;}
                    }
                    if(action==13)edit.step=(edit.step+1)%4;
                    if(action==12 || action==14)edit.adjust(action-13);
                }else if(panel==editFav){
                    if(action>=0 && action<6){selected=fav.data.freq[page*6+action];break;}
                    int pages=(fav.data.count+5)/6;
                    page=(page+pages+(action==12?-1:action==14?1:key.dir))%pages;
                }else if(action==4 && !sw.running && !sw.count){
                    // Impulse uses its own GFSK setup; the caller restores the meter profile.
                    modem=true;
                    if(const char *err=Pulse::panel(mod,radio,selected,usb))return err;
                    lastInput=millis();continue;
                }else if(action==0 || action==1){
                    sw.start(action==1);
                }else if(action==2){
                    if(sw.running){sw.running=false;sw.report();}
                    else sw=Sweep{};
                }else if(action==3 && sw.count){selected=sw.best;break;}
            }
        }else dirty=true;
        if(sw.running){
            if(const char *err=sw.sample(mod,radio,fav.data))return err;
            if(!sw.running){sw.report();dirty=true;lastInput=millis();}
        }else{
            if(sw.count && millis()-lastInput>=30000)break;
            delay(12);
        }
    }
    if(radio.standby()!=RADIOLIB_ERR_NONE || radio.calibrateImage(selected/1000.0f)!=RADIOLIB_ERR_NONE)
        return "Kanalfehler";
    return nullptr;
}
