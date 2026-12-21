// Included once by the Ultra main menu, outside namespace Watch.
#include "core/sd_functions.h"
#include "ultra_sub_file.h"
#include "ultra_meter.inc"
#include "ultra_packet.inc"
#include "ultra_send.inc"
#include "ultra_ook_view.h"   // liri10: read-only .ook viewer (pure checks)
#include "ultra_ook_sub.h"    // liri18-ooksub: .ook -> RAW .sub text (pure)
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
        });
        if(ok && rx.valid) accept(rx.data,rx.dbm);
    }
    void meter(){
        UltraMeter::Received rx;
        UltraMeter::openMeter(unsaved?nullptr:&rx);
        if(rx.valid && !returnToMenu && !ultraStopping())accept(rx.data,rx.dbm);
    }
    void accept(const uint8_t *payload,int strength){
        if(unsaved || UltraPacket::validate(payload,UltraPacket::bytes))return;
        auto *buf=(uint8_t*)heap_caps_malloc(UltraPacket::bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!buf){displayError("RAM fehlt",true);return;}
        memcpy(buf,payload,UltraPacket::bytes);
        free(data);
        data=buf; size=UltraPacket::bytes; packet=true; unsaved=true; viewOnly=false;
        dbm=strength; name="Empfangen";
        if(ultraOverlayBusy()) ultraOverlayOpen();
        details();
    }
    // Back from a recording or the file info returns to the same folder with
    // the file preselected; Back there leaves to the Sub-GHz menu.
    void open() {
        if(unsaved){displayInfo("Erst speichern",true);return;}
        if (!setupSdCard()) { displayError("SD fehlt",true); return; }
        String folder="/";
        for(bool again=false;;again=true){
            if(again) loopSdBackExits=true;
            String path=loopSD(SD,true,"SUB|TWP|RSSI|OOK",folder);
            if (!path.length() || returnToMenu || ultraStopping()) return;
            const int slash=path.lastIndexOf('/');
            folder=slash>0?path.substring(0,slash):String("/");
            loopSdSelect=path.substring(slash+1);
            load(path);
            if (returnToMenu || ultraStopping()) { loopSdSelect=""; return; }
        }
    }
    void load(const String &path) {
        String ext=path.substring(path.lastIndexOf('.')+1);
        if(ext.equalsIgnoreCase("rssi")){UltraMeter::review(path);return;}
        if(ext.equalsIgnoreCase("ook")){
            // Read-only view. Drop any earlier .sub/.twp so "Senden" cannot pick it up afterwards.
            free(data);data=nullptr;size=0;packet=false;dbm=0;name="";viewOnly=true;
            UltraMeter::OokView::review(path);
            return;
        }
        const bool twp=ext.equalsIgnoreCase("twp");
        if (!twp && !ext.equalsIgnoreCase("sub")) { displayError("Nur .sub / .twp",true); return; }
        File f=SD.open(path,FILE_READ);
        if (!f || f.isDirectory()) { displayError("SD Lesefehler",true); return; }
        size_t n=f.size();
        if(twp && n!=UltraPacket::bytes){displayError("Paketlaenge falsch",true);return;}
        if (!n || n>maxBytes) { displayError("Leer / >256 KiB",true); return; }
        auto *buf=(uint8_t*)heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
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
    void optionsMenu() override {
        Document doc;
        int index=0;
        while (!returnToMenu && !ultraStopping()) {
            std::vector<Option> rows;
            rows.emplace_back("Datei öffnen",[&](){doc.open();});
            rows.emplace_back("Dateiinfo",[&](){doc.details();});
            rows.emplace_back("Kopie speichern",[&](){doc.save();});
            rows.emplace_back("Signalmesser",[&](){doc.meter();});
            rows.emplace_back("Empfangen",[&](){doc.receive();});
            rows.emplace_back("Senden",[&](){
                if(doc.viewOnly) return;
                if(!doc.data || doc.packet) UltraSend::openTest(doc.data,doc.size);
                else if(!doc.txWhy) UltraSubTx::open(doc.data,doc.size,doc.meta,doc.name);
            });
            rows[1].enabled=rows[2].enabled=doc.data!=nullptr;
            rows[5].enabled=!doc.viewOnly && (!doc.data || doc.packet || !doc.txWhy);
            if(doc.unsaved) rows[2].label="Paket speichern";
            ultraChildBack=false;
            index=loopOptions(rows,MENU_TYPE_SUBMENU,"Sub-GHz",index);
            if (index<0) break;
        }
    }
};
static Menu menu;
}
