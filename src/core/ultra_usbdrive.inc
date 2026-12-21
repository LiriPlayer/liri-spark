// Liri Spark: Schnellzugriff «USB-Laufwerk».
// SD-Karte als USB-Massenspeicher (Windows: Laufwerk in «Dieser PC»).
// LittleFS kennt Windows nicht: es wird vorher nach SD /Intern gespiegelt und
// nur nach «Auswerfen» am PC zurueckkopiert (neue und geaenderte Dateien,
// geloeschte bleiben auf der Uhr). Ende = Neustart, damit COM6 sicher zurueckkommt.
// Ausfall: Kabel ab ohne Auswerfen -> nichts zurueckkopieren, Hinweis am Display.
#include <USB.h>
#include <USBMSC.h>
#include <LittleFS.h>
#include <SD.h>
#include "soc/rtc_cntl_reg.h"
#include "soc/usb_serial_jtag_reg.h"
namespace UsbDrive {
static const char *kMirror="/Intern";
static volatile bool ejected=false;
static volatile int32_t usbEvent=-1;
static volatile bool ioError=false;
static uint32_t secSize=512;

static int32_t onRead(uint32_t lba,uint32_t offset,void *buffer,uint32_t size){
    uint8_t *out=static_cast<uint8_t*>(buffer);
    if(offset==0 && size%secSize==0){
        for(uint32_t i=0;i<size/secSize;++i)
            if(!SD.readRAW(out+i*secSize,lba+i)){ioError=true;return -1;}
        return size;
    }
    uint8_t tmp[512];                       // seltener Fall: Teilsektor
    uint32_t done=0;
    while(done<size){
        const uint32_t pos=offset+done, sec=lba+pos/secSize, in=pos%secSize;
        if(!SD.readRAW(tmp,sec)){ioError=true;return -1;}
        const uint32_t n=min(size-done,secSize-in);
        memcpy(out+done,tmp+in,n); done+=n;
    }
    return size;
}
static int32_t onWrite(uint32_t lba,uint32_t offset,uint8_t *buffer,uint32_t size){
    if(offset==0 && size%secSize==0){
        for(uint32_t i=0;i<size/secSize;++i)
            if(!SD.writeRAW(buffer+i*secSize,lba+i)){ioError=true;return -1;}
        return size;
    }
    uint8_t tmp[512];
    uint32_t done=0;
    while(done<size){
        const uint32_t pos=offset+done, sec=lba+pos/secSize, in=pos%secSize;
        if(!SD.readRAW(tmp,sec)){ioError=true;return -1;}
        const uint32_t n=min(size-done,secSize-in);
        memcpy(tmp+in,buffer+done,n);
        if(!SD.writeRAW(tmp,sec)){ioError=true;return -1;}
        done+=n;
    }
    return size;
}
static bool onStartStop(uint8_t,bool start,bool loadEject){
    if(!start && loadEject) ejected=true;
    return true;
}

// Dateiliste ohne offene Ordner-Handles (SD hat nur wenige Handles).
static bool skipName(const String &n){
    return n.startsWith("._") || n==".DS_Store" || n=="Thumbs.db" || n=="desktop.ini";
}
static void listFiles(fs::FS &fs,const String &root,std::vector<String> &files,std::vector<String> *dirs=nullptr){
    std::vector<String> todo{root};
    while(!todo.empty()){
        const String dir=todo.back(); todo.pop_back();
        File d=fs.open(dir);
        if(!d || !d.isDirectory()) continue;
        for(File f=d.openNextFile();f;f=d.openNextFile()){
            String path=f.path();
            const String name=path.substring(path.lastIndexOf('/')+1);
            const bool isDir=f.isDirectory();
            f.close();
            if(skipName(name)) continue;
            if(isDir){todo.push_back(path); if(dirs) dirs->push_back(path);}
            else files.push_back(path);
        }
        d.close();
    }
}
static bool makeParents(fs::FS &fs,const String &path){
    for(int i=path.indexOf('/',1);i>0;i=path.indexOf('/',i+1)){
        const String dir=path.substring(0,i);
        if(!fs.exists(dir) && !fs.mkdir(dir)) return false;
    }
    return true;
}
static bool same(fs::FS &a,const String &pa,fs::FS &b,const String &pb,uint8_t *buf,size_t len){
    File fa=a.open(pa,FILE_READ);
    File fb=b.open(pb,FILE_READ);
    bool eq=fa && fb && !fa.isDirectory() && !fb.isDirectory() && fa.size()==fb.size();
    const size_t half=len/2;
    while(eq){
        const int na=fa.read(buf,half);
        const int nb=fb.read(buf+half,half);
        if(na!=nb || na<0){eq=false;break;}
        if(na==0) break;
        if(memcmp(buf,buf+half,na)) eq=false;
    }
    if(fa) fa.close();
    if(fb) fb.close();
    return eq;
}
// Schreibt erst in <ziel>.usbtmp und benennt dann um: Strom weg = alte Datei bleibt.
static bool copy(fs::FS &src,const String &ps,fs::FS &dst,const String &pd,uint8_t *buf,size_t len){
    if(!makeParents(dst,pd)) return false;
    const String tmp=pd+".usbtmp";
    File in=src.open(ps,FILE_READ);
    if(!in) return false;
    File out=dst.open(tmp,FILE_WRITE);
    if(!out){in.close();return false;}
    bool ok=true;
    for(int n;ok && (n=in.read(buf,len))>0;) ok=out.write(buf,n)==size_t(n);
    const size_t want=in.size();
    in.close(); out.close();
    if(ok){File chk=dst.open(tmp,FILE_READ); ok=chk && chk.size()==want; if(chk) chk.close();}
    if(ok && dst.exists(pd) && &dst==&SD) ok=dst.remove(pd);   // FAT: rename ueberschreibt nicht
    if(ok) ok=dst.rename(tmp,pd);
    if(!ok) dst.remove(tmp);
    return ok;
}
struct Result { int checked=0, copied=0, failed=0; };
static Result mirror(uint8_t *buf,size_t len){
    Result r;
    std::vector<String> files;
    listFiles(LittleFS,"/",files);
    for(const auto &p:files){
        ++r.checked;
        const String dst=String(kMirror)+p;
        if(same(LittleFS,p,SD,dst,buf,len)) continue;
        if(copy(LittleFS,p,SD,dst,buf,len)) ++r.copied; else ++r.failed;
    }
    // Exakter Spiegel: was auf der Uhr fehlt, verschwindet auch aus /Intern,
    // sonst kaeme eine auf der Uhr geloeschte Datei beim Zurueckkopieren wieder.
    std::vector<String> old,dirs;
    listFiles(SD,kMirror,old,&dirs);
    const size_t cut=strlen(kMirror);
    for(const auto &p:old) if(!LittleFS.exists(p.substring(cut))) SD.remove(p);
    for(auto d=dirs.rbegin();d!=dirs.rend();++d) if(!LittleFS.exists(d->substring(cut))) SD.rmdir(*d);
    if(!SD.exists(kMirror)) SD.mkdir(kMirror);
    return r;
}
static Result restore(uint8_t *buf,size_t len){
    Result r;
    std::vector<String> files,dirs;
    listFiles(SD,kMirror,files,&dirs);
    const size_t cut=strlen(kMirror);
    for(const auto &d:dirs){ const String p=d.substring(cut); if(!LittleFS.exists(p)) LittleFS.mkdir(p); }
    for(const auto &p:files){
        if(p.endsWith(".usbtmp")) continue;
        ++r.checked;
        const String dst=p.substring(cut);
        if(dst.isEmpty() || same(SD,p,LittleFS,dst,buf,len)) continue;
        File f=SD.open(p,FILE_READ);
        const size_t size=f?f.size():0;
        if(f) f.close();
        File old=LittleFS.open(dst,FILE_READ);
        const size_t had=old?old.size():0;
        if(old) old.close();
        if(LittleFS.totalBytes()-LittleFS.usedBytes()+had < size+8192){++r.failed;continue;}
        if(copy(SD,p,LittleFS,dst,buf,len)) ++r.copied; else ++r.failed;
    }
    return r;
}

static void screen(const char *title,const String &a,const String &b,const String &c,uint16_t cInk){
    const auto &p=SparkUI::menu();
    const int w=tftWidth,h=tftHeight,cx=w/2;
    tft.fillScreen(TFT_BLACK);
    ultraText(title,cx,h/2-120,w-80,p.accent,TFT_BLACK);
    ultraText(a,cx,h/2-50,w-60,TFT_WHITE,TFT_BLACK);
    ultraText(b,cx,h/2-10,w-60,TFT_WHITE,TFT_BLACK);
    ultraText(c,cx,h/2+60,w-60,cInk,TFT_BLACK);
}
static String stateText(){
    switch(usbEvent){
        case ARDUINO_USB_STARTED_EVENT: case ARDUINO_USB_RESUME_EVENT: return "Mit PC verbunden";
        case ARDUINO_USB_SUSPEND_EVENT: case ARDUINO_USB_STOPPED_EVENT: return "Kabel getrennt?";
        default: return "Warte auf PC ...";
    }
}
static bool anyInput(){
    const bool hit=touchPoint.pressed||SelPress||EscPress||NextPress||PrevPress||UpPress||DownPress;
    if(hit){
        inputLock();
        touchPoint.Clear();
        SelPress=EscPress=NextPress=PrevPress=UpPress=DownPress=false;
        AnyKeyPress=false;
        inputUnlock();
    }
    return hit;
}
static void note(const String &s){        // fuer USB-Test nach dem Neustart: "nav usbinfo"
    Preferences p;
    if(p.begin("ultra-ui",false)){p.putString("usbLast",s);p.end();}
}
static void finish(const String &line1,const String &line2,uint16_t ink){
    screen("USB-Laufwerk",line1,line2,"Neustart ...",ink);
    delay(2500);
    // Die USB-Umschaltung auf OTG liegt im RTC-Bereich und ueberlebt ESP.restart():
    // ohne Ruecksetzen bleibt COM6 nach dem Neustart weg (am Geraet gemessen 20.12.).
    // Gleiche Schritte wie usb_switch_to_cdc_jtag() im Arduino-Kern (dort static).
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG,RTC_CNTL_SW_HW_USB_PHY_SEL|RTC_CNTL_SW_USB_PHY_SEL|RTC_CNTL_USB_PAD_ENABLE);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG,USB_SERIAL_JTAG_PHY_SEL);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG,USB_SERIAL_JTAG_USB_PAD_ENABLE);
    delay(100);                            // PC sieht Trennung -> meldet COM6 neu an
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG,USB_SERIAL_JTAG_USB_PAD_ENABLE);
    ESP.restart();
}

static void run(){
    // Der Menuepunkt selbst ist ein Tool-Rahmen; nur echte Daueraufgaben (Timer, GPS, Aufnahme ...) sperren.
    if(ultraView().kind!=Activity::None){displayError("Erst App stoppen",true);return;}
    if(!setupSdCard()){displayError("Keine SD-Karte",true);return;}
    screen("USB-Laufwerk","Uhr-Speicher","nach SD /Intern ...","",TFT_WHITE);
    const size_t len=4096;
    uint8_t *buf=(uint8_t*)malloc(len);
    if(!buf){displayError("Kein Speicher",true);return;}
    const Result m=mirror(buf,len);
    Serial.printf("[USB-Laufwerk] Spiegel %d Dateien, %d kopiert, %d Fehler\n",m.checked,m.copied,m.failed);
    String log="Spiegel "+String(m.checked)+"/"+String(m.copied)+"/"+String(m.failed);
    if(m.failed){
        std::vector<Option> ask={{"Abbrechen",[](){}},{"Trotzdem starten",[](){}}};
        if(loopOptions(ask,MENU_TYPE_SUBMENU,(String(m.failed)+" Fehler beim Spiegeln").c_str())!=1){free(buf);return;}
    }
    secSize=SD.sectorSize();
    const uint32_t sectors=SD.numSectors();
    if(secSize!=512 || !sectors){free(buf);displayError("SD-Fehler",true);return;}
    Serial.println("[USB-Laufwerk] Start, COM6 wird getrennt");
    Serial.flush();
    delay(100);
    ejected=false; ioError=false; usbEvent=-1;
    auto *msc=new USBMSC();
    msc->vendorID("Liri");
    msc->productID("Spark Watch");
    msc->productRevision("1.0");
    msc->onRead(onRead);
    msc->onWrite(onWrite);
    msc->onStartStop(onStartStop);
    msc->mediaPresent(true);
    msc->begin(sectors,secSize);
    USB.onEvent([](void*,esp_event_base_t base,int32_t id,void*){ if(base==ARDUINO_USB_EVENTS) usbEvent=id; });
    USB.begin();
    String shown;
    bool cancelled=false;
    while(!ejected){
        const String now=stateText()+(ioError?"  ·  SD-Fehler":"");
        if(now!=shown){
            screen("USB-Laufwerk","Am PC: neues Laufwerk","Ende: am PC Auswerfen",now,
                   usbEvent==ARDUINO_USB_SUSPEND_EVENT||usbEvent==ARDUINO_USB_STOPPED_EVENT||ioError?TFT_ORANGE:SparkUI::menu().accent);
            shown=now;
        }
        previousMillis=millis();          // Display bleibt an, solange das Laufwerk aktiv ist
        if(anyInput()){
            std::vector<Option> ask={{"Weiter warten",[](){}},{"Beenden ohne Übernahme",[](){}}};
            if(loopOptions(ask,MENU_TYPE_SUBMENU,"Nicht ausgeworfen")==1){cancelled=true;break;}
            returnToMenu=false;
            shown="";
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    msc->mediaPresent(false);
    delay(300);
    log+=" SD "+String(sectors)+(ioError?" IO-Fehler":"");
    if(cancelled){ free(buf); note(log+" abgebrochen"); finish("Nicht ausgeworfen:","Intern nicht übernommen",TFT_ORANGE); }
    screen("USB-Laufwerk","Ausgeworfen","Intern zurück zur Uhr ...","",TFT_WHITE);
    closeSdCard();                         // FAT-Puffer der Uhr ist veraltet -> neu einbinden
    Result r;
    if(setupSdCard()) r=restore(buf,len); else r.failed=1;
    free(buf);
    note(log+" ausgeworfen, Rueck "+String(r.checked)+"/"+String(r.copied)+"/"+String(r.failed));
    if(r.failed) finish(String(r.copied)+" übernommen",String(r.failed)+" Fehler",TFT_ORANGE);
    finish(r.copied?String(r.copied)+" Dateien übernommen":String("Keine Änderung"),"Fertig",SparkUI::menu().accent);
}
} // namespace UsbDrive
void ultraUsbDrive(){UsbDrive::run();}
void ultraUsbInfo(){
    Preferences p; String s="-";
    if(p.begin("ultra-ui",true)){s=p.getString("usbLast","-");p.end();}
    Serial.println("[USB-Laufwerk] "+s);
}
