// Included once by the Ultra main menu, outside namespace Watch.
#include "core/sd_functions.h"
#include "ultra_sub_file.h"
#include "ultra_meter.inc"
#include "ultra_packet.inc"
#include "ultra_send.inc"
#include "ultra_probe.inc"      // 24.12.2026 Etappe 0: Messprobe ueber USB
#include "ultra_ook_view.h"   // liri10: read-only .ook viewer (pure checks)
#include "ultra_ook_sub.h"    // liri18-ooksub: .ook -> RAW .sub text (pure)
#include "ultra_pick.h"       // E1: picker order + day labels (pure)
extern std::vector<FileList> fileList;   // list loopSD is showing (sd_functions.cpp)
namespace UltraMeter {
#include "ultra_ook_view.inc"
}
namespace UltraSub {
static void pulse(int x, int y, uint16_t c) {
    const int8_t points[][2]={{-20,3},{-14,3},{-14,-8},{-6,-8},{-6,12},
                              {3,12},{3,-13},{11,-13},{11,3},{19,3}};
    for (unsigned i=1; i<sizeof(points)/sizeof(*points); ++i) {
        int a=points[i-1][0], b=points[i-1][1], d=points[i][0], e=points[i][1];
        tft.fillRoundRect(x+min(a,d)-1,y+min(b,e)-1,abs(a-d)+3,abs(b-e)+3,1,c);
    }
}
// E1 · picker order/labels for /SubGHz and /SubGHz/Aufnahmen (rules in ultra_pick.h).
static bool pickLess(const String &folder,const FileList &a,const FileList &b){
    if(folder.equalsIgnoreCase("/SubGHz/Aufnahmen"))
        return UltraPick::recLess(a.folder,a.filename.c_str(),b.folder,b.filename.c_str());
    if(folder.equalsIgnoreCase("/SubGHz"))
        return UltraPick::subLess(a.folder,a.filename.c_str(),b.folder,b.filename.c_str());
    return UltraPick::defaultLess(a.folder,a.filename.c_str(),b.folder,b.filename.c_str());
}
static int pickTop=0;          // highest day number of the list being shown (for "Heute")
static bool pickClock=false;
static tm pickDate{};
static String pickLabel(const String &folder,const FileList &f){
    if(!f.folder || !folder.equalsIgnoreCase("/SubGHz/Aufnahmen")) return f.filename+(f.folder?"/":"");
    if(&f==&fileList.front()){ // first entry of a freshly read list: top day + clock once per list
        pickTop=0;
        for(auto &e:fileList) if(e.folder && !e.operation) pickTop=max(pickTop,UltraPick::dayNum(e.filename.c_str()));
        pickClock=UltraMeter::recClock(pickDate);
    }
    char out[32];
    if(UltraPick::dayLabel(f.filename.c_str(),pickTop,pickClock,pickDate.tm_mday,pickDate.tm_mon+1,out,sizeof(out)))
        return String(out)+"/";
    return f.filename+"/";
}
// SD missing: offer "Erneut prüfen" instead of a dead end.
static bool sdReady(){
    while(!setupSdCard()){
        std::vector<Option> o={{"Erneut prüfen",[](){}},{"Zurück",[](){}}};
        if(loopOptions(o,MENU_TYPE_SUBMENU,"Keine SD-Karte")!=0 || returnToMenu || ultraStopping()) return false;
    }
    return true;
}
static void ultraDpOpenLevel(const String &path);
static void ultraDpOpenSub(const String &path);   // S19: D+ file window
struct Document {
    uint8_t *data=nullptr;
    size_t size=0;
    Summary meta;
    String name;
    bool packet=false,unsaved=false;
    bool viewOnly=false;   // liri10: a .ook was viewed last, nothing loaded may be sent from here
    const char *txWhy="Nur Datei";   // liri18: nullptr = RAW .sub can be sent
    int dbm=0;
    ~Document(){ free(data); }
    void receive(){
        if(unsaved){displayInfo("Erst speichern",true);return;}
        UltraPacket::Reception rx;
        bool ok=UltraMeter::withRadio([&](Module &mod,SX1262 &radio){
            return rx.listen(mod,radio);
        },"Empfang");
        if(ok && rx.valid) accept(rx.data,rx.dbm);
    }
    void meter(bool lora=false){
        UltraMeter::Received rx;
        UltraMeter::openMeter(unsaved || !lora?nullptr:&rx,lora);
        if(rx.valid && !returnToMenu && !ultraStopping())accept(rx.data,rx.dbm);
    }
    void accept(const uint8_t *payload,int strength){
        if(unsaved || UltraPacket::validate(payload,UltraPacket::bytes))return;
        auto *buf=UltraMeter::fileBuffer(UltraPacket::bytes,true);
        if(!buf){displayError("RAM fehlt",true);return;}
        memcpy(buf,payload,UltraPacket::bytes);
        free(data);
        data=buf; size=UltraPacket::bytes; packet=true; unsaved=true; viewOnly=false;
        dbm=strength; name="Empfangen";
        if(ultraOverlayBusy()) ultraOverlayOpen();
        details();
    }
    // E1 · Back rule: back from a file returns to the same folder with the file selected; Back
    // climbs folder by folder down to the entry folder (/SubGHz or /SubGHz/Aufnahmen) and from
    // there to the Sub-GHz menu. Missing entry folder → SD root with a short hint.
    void open(const char *entry="/SubGHz") {
        if(unsaved){displayInfo("Erst speichern",true);return;}
        if (!sdReady()) return;
        String folder=entry, select="";
        for(;;){
            LoopSdCtx ctx;
            ctx.floor=entry;
            ctx.select=select;
            ctx.missingHint=String(entry)+" fehlt - SD-Wurzel";
            ctx.othersRow=true;
            ctx.less=pickLess;
            ctx.label=pickLabel;
            String path=loopSD(SD,true,"SUB|TWP|RSSI|OOK",folder,false,&ctx);
            if (!path.length() || returnToMenu || ultraStopping()) return;
            const int slash=path.lastIndexOf('/');
            folder=slash>0?path.substring(0,slash):String("/");
            select=path.substring(slash+1);
            load(path);
            if (returnToMenu || ultraStopping()) return;
        }
    }
    // E1/B1: every open first drops the previous file, so "Senden" can never point to an old .sub
    // after a .rssi/.ook view, a read error or a missing file.
    void clear(){
        free(data);data=nullptr;size=0;packet=false;dbm=0;name="";viewOnly=false;txWhy="Nur Datei";meta=Summary();
    }
    void load(const String &path) {
        clear();
        String ext=path.substring(path.lastIndexOf('.')+1);
        if(ext.equalsIgnoreCase("rssi")){viewOnly=true;ultraDpOpenLevel(path);return;}
        if(ext.equalsIgnoreCase("ook")){
            viewOnly=true;   // read-only view, nothing loaded may be sent from here
            UltraMeter::OokView::review(path);
            return;
        }
        const bool twp=ext.equalsIgnoreCase("twp");
        if(ext.equalsIgnoreCase("sub")){viewOnly=true;ultraDpOpenSub(path);return;}
        if (!twp && !ext.equalsIgnoreCase("sub")) { displayError("Nur .sub / .twp",true); return; }
        File f=SD.open(path,FILE_READ);
        if (!f || f.isDirectory()) { displayError("SD Lesefehler",true); return; }
        size_t n=f.size();
        if(twp && n!=UltraPacket::bytes){displayError("Paketlaenge falsch",true);return;}
        if (!n || n>maxBytes) { displayError("Leer / >2 MB",true); return; }
        auto *buf=UltraMeter::fileBuffer(n,twp);
        if (!buf) { displayError("RAM fehlt",true); return; }
        Summary temp;
        const char *err=f.read(buf,n)!=n ? "SD Lesefehler" :
                        twp ? UltraPacket::validate(buf,n) : inspect(buf,n,temp);
        f.close();
        if (err) { free(buf); displayError(err,true); return; }
        free(data);
        data=buf; size=n; meta=temp; name=path.substring(path.lastIndexOf('/')+1);
        packet=twp; dbm=0; viewOnly=false;
        txWhy="Nur Datei";
        if(!twp){ UltraSubTx::Loaded l; txWhy=UltraSubTx::prepare(data,size,meta,l); }
        details();
    }
    void details() const {
        if (!data) { displayInfo("Erst Datei laden",true); return; }
        if(packet){
            char source[24],number[24];
            snprintf(source,sizeof(source),"%d dBm",dbm);
            snprintf(number,sizeof(number),"Test #%u",unsigned(data[19])*256+data[20]);
            const String fields[]={name,number,"868,3 MHz","23 Bytes",dbm?source:"Von SD","CRC OK"};
            std::vector<Option> rows;
            for(const auto &s:fields) rows.emplace_back(s,[](){});
            loopOptions(rows,MENU_TYPE_SUBMENU,"Testpaket");
            return;
        }
        char mhz[28];
        snprintf(mhz,sizeof(mhz),"%lu.%06lu MHz",(unsigned long)(meta.hz/1000000),
                 (unsigned long)(meta.hz%1000000));
        String preset(meta.preset);
        if (preset.startsWith("FuriHalSubGhzPreset")) preset.remove(0,strlen("FuriHalSubGhzPreset"));
        std::vector<Option> rows;
        const String fields[]={name,String(mhz),String(meta.raw?"RAW":"Key")+" / "+meta.protocol,
                               preset,String((unsigned long)size)+" Bytes",String(txWhy?txWhy:"Senden möglich")};
        for (const auto &s : fields) rows.emplace_back(s,[](){});
        loopOptions(rows,MENU_TYPE_SUBMENU,"Dateiinfo");
    }
    void save() {
        if (!data) { displayInfo("Erst Datei laden",true); return; }
        if(packet && UltraPacket::validate(data,size)){displayError("Paket ungueltig",true);return;}
        if (!setupSdCard() || (!SD.exists("/SubGHz") && !SD.mkdir("/SubGHz"))) {
            displayError("SD nicht bereit",true); return;
        }
        char dst[40], tmp[40];
        bool available=false;
        for (int i=0;i<12;++i) {
            unsigned long id=esp_random();
            snprintf(dst,sizeof(dst),"/SubGHz/U%08lX.%s",id,packet?"twp":"sub");
            snprintf(tmp,sizeof(tmp),"/SubGHz/U%08lX.tmp",id);
            if (!SD.exists(dst) && !SD.exists(tmp)) { available=true; break; }
        }
        if (!available) { displayError("Kein Dateiname",true); return; }
        File out=SD.open(tmp,FILE_WRITE);
        if (!out) { displayError("SD Schreibfehler",true); return; }
        bool ok=out.write(data,size)==size;
        out.close();
        File checkFile=SD.open(tmp,FILE_READ);
        ok=ok && checkFile && checkFile.size()==size;
        uint8_t part[256];
        for (size_t pos=0; ok && pos<size; pos+=sizeof(part)) {
            const size_t len=min(sizeof(part),size-pos);
            ok=!ultraStopping() && checkFile.read(part,len)==len && !memcmp(data+pos,part,len);
        }
        checkFile.close();
        if (!ok || ultraStopping() || returnToMenu || SD.exists(dst) || !SD.rename(tmp,dst)) {
            SD.remove(tmp);
            if (!ultraStopping()) displayError("Kopie fehlgeschlagen",true);
            return;
        }
        unsaved=false;
        displaySuccess(dst,true);
    }
};
class Menu final : public MenuItemInterface {
public:
    Menu():MenuItemInterface("Sub-GHz") {}
    bool hasTheme() override { return false; }
    const String &themePath() override { static const String empty; return empty; }
    void drawIcon(float) override { pulse(iconCenterX,iconCenterY,bruceConfig.priColor); }
    void optionsMenu() override;   // S19: D+ (below)
};
static Menu menu;
}
#include "ultra_groups.h"
#include "ultra_dplus.inc"
#include "ultra_mesh_ui.inc"
#include "ultra_remote_ui.inc"
#include "ultra_finder.inc"     // 29.12.2026 Frequenzfinder
#include "ultra_learn.inc"      // 1.1.2027 FB6 Taste anlernen (nach Finder)
#include "ultra_remote_impl.inc" // 31.12.2026 FB1-Backend (nach Finder: nutzt Senden/Finder/withRadio)
void ultraLevelFile(const String &path){ UltraDp::levelWindow(path); }            // Dateien › Zuletzt (.rssi)
static void ultraDpFile(FS &fs,const String &path){ UltraDp::fileWindow(fs,path,false); }
void ultraSubText(FS &fs,const String &path){ UltraDp::textExport(fs,path); }   // Dateimenü «In Text umwandeln»
void ultraSubTextUsb(const String &path){                                  // USB test "nav subtext:<path>"
    String folder; const char *note=nullptr;
    const char *e=UltraDp::textConvert(SD,path,folder,note);
    Serial.printf("[Text] result=%s\n",e?e:"ok");
}
void ultraRecUsb(const String &s){ UltraMeter::recUsb(s); }
static void ultraDpDry(){ UltraDp::dryNext=true; }
// E1 · after a recording: save (again if the card was missing), then choose what to send. Only existing D+
// parts until the design for the new Signalmesser exists (vorbereitung/subghz/aufnahme-neu/PROMPT-Codex.md).
static void UltraMeter::ultraRecDone(UltraMeter::LiveRec::Live &l){
    using namespace UltraMeter::LiveRec;
    const bool quiet=ultraStopping() || returnToMenu;
    UltraRec::Clean c;
    Saved o;
    for(;;){
        if(!quiet) displayInfo("Speichert ...",false);
        const char *err=save(l,c,o,quiet);
        if(!err) break;
        Serial.printf("[LiveRec] save: %s\n",err);
        if(quiet || ultraStopping()) return;
        if(!l.cut.pulses){ displayInfo("Kein Signal aufgenommen",true); return; }
        std::vector<Option> r={{"Nochmals speichern",[](){}},{"Verwerfen",[](){}}};
        if(loopOptions(r,MENU_TYPE_SUBMENU,err)!=0 || returnToMenu || ultraStopping()) return;
    }
    if(quiet) return;
    int focus=0;
    for(;;){
        std::vector<UltraDp::Row> rows;std::vector<int> id;
        auto row=[&](int i,int ico,const char *t,const String &sub){ rows.push_back({ico,t,sub,0}); id.push_back(i); };
        if(o.clean.length()) row(0,UltraDp::iSend,"Ohne Rauschen",(o.name.length()?o.name:String("Unbekannt"))+" \xC2\xB7 "+String((unsigned long)o.pulses)+" Impulse");
        row(1,UltraDp::iWave,"Original","1:1 \xC2\xB7 "+UltraDp::durationText(o.spanUs)+(o.gaps?" \xC2\xB7 "+String((unsigned long)o.gaps)+" L\xC3\xBC""cken":String("")));
        if(o.bursts>1) row(2,UltraDp::iPlay,"Nur Signal","1 von "+String((unsigned long)o.bursts)+" Signalen");
        row(3,UltraDp::iRec,"Nochmals","Neue Aufnahme");
        const int a=UltraDp::listScreen(l.why?String(l.why):String("Gespeichert"),UltraDp::leaf(o.original),rows,focus);
        if(a<0 || returnToMenu || ultraStopping()) return;
        focus=a;
        const int k=id[a];
        if(k==3) return;
        if(k==2 && !o.signal.length()){
            uint32_t n=0;const uint32_t part=bestBurst(c,l.edges,n);
            const String p=o.original.substring(0,o.original.length()-4)+"_signal.sub";
            if(const char *e=writeSub(p,uint32_t(l.khz)*1000,l.preset(),[&](auto f){burst(c,l.edges,part,f);})){ displayError(e,true); continue; }
            o.signal=p;
        }
        UltraDp::fileWindow(SD,k==0?o.clean:k==1?o.original:o.signal,false);
    }
}
namespace UltraSub {
static void ultraDpOpenSub(const String &path){ UltraDp::fileWindow(SD,path,false); }
static void ultraDpOpenLevel(const String &path){ UltraDp::levelWindow(path); }
static void loraMeter();
static void loraPacket();
// S19 · Sub-GHz after design D+. All former entries stay reachable.
void Menu::optionsMenu(){
    Document doc;
    if(!sdReady()) return;
    UltraDp::HubActions a;
    a.openFile=[&](const String &path,bool resume){
        String low=path; low.toLowerCase();
        if(low.endsWith(".sub")){ UltraDp::fileWindow(SD,path,resume); return; }
        doc.load(path);
        if(!doc.packet || !doc.data || returnToMenu || ultraStopping()) return;
        std::vector<Option> o={{"Senden",[&](){UltraSend::openTest(doc.data,doc.size);}},{"Dateiinfo",[&](){doc.details();}},{"Zur\303\274ck",[](){}}};
        loopOptions(o,MENU_TYPE_SUBMENU,"Testpaket");
    };
    a.folders=[&](){doc.open("/");};
    a.record=[&](){doc.meter();};
    a.meter=[&](){doc.meter();};
    a.lora=[](){loraMeter();};
    a.packet=[](){loraPacket();};
    a.finder=[](){UltraMeter::Finder::open();UltraOv::end();};
    a.remote=[&](){RemoteUI::home();UltraOv::end();};
    UltraDp::subHub(a);
    UltraOv::end();
    ultraHideMenu();
}
// Sub-GHz > Mehr
static void loraMeter(){
    Document doc;
    doc.meter(true);
    if(doc.unsaved && !returnToMenu && !ultraStopping() && sdReady()) doc.save();
}
static void loraPacket(){
    Document doc;
    UltraDp::packetScreen([&](int i){
        if(i==0) doc.receive();
        else if(i==1) UltraSend::openTest(doc.packet?doc.data:nullptr,doc.packet?doc.size:0);
        else if(i==2) doc.save();
        else if(doc.data) doc.details();
        else doc.open("/SubGHz");
    });
    UltraOv::end();
    ultraHideMenu();
}
}
