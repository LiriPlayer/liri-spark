#include "ultra_time.h"
#include "ultra_theme.h"
#include "ultra_menu_state.h"
#include "modules/badusb_ble/ducky_typer.h"
#include <WiFi.h>
#include <ArduinoJson.h>
extern bool ultraFinishHome();
extern int ultraDischargePercent();
static std::atomic<int> alarmMinute{-1};
static std::atomic<bool> ringing{false};
static std::atomic<bool> tickReady{false};
static uint32_t ringSince=0;
struct Sample {uint32_t when; int percent;};
static Sample history[49];
static int head=0, samples=0;
static void ultraLoadExtras(){
    if(tickReady.load())return;
    Preferences p;
    if(p.begin("ultra-ui",true)){
        int v=p.getInt("alarm",-1);
        if(v>=0 && v<1440)alarmMinute.store(v);
        p.end();
    }
    tickReady.store(true);
}
void ultraSilence(){ringing.store(false);}
bool ultraRinging(){return ringing.load();}
static String hhmm(int minutes){
    char b[12];snprintf(b,sizeof b,"%02d:%02d",minutes/60,minutes%60);
    return String(b);
}
// Input task polls the system clock, seeded by init_clock() from the RTC.
// No drawing and no writes to flash in this task.
void ultraTick(){
    if(!tickReady.load())return;
    static uint32_t nextPoll=0,nextSample=0;
    uint32_t tick=millis();
    if(int32_t(tick-nextPoll)<0)return;
    nextPoll=tick+500;
    if(int32_t(tick-nextSample)>=0){
        nextSample=tick+300000;
        int value=ultraDischargePercent();
        inputLock();
        if(value>=0 && value<=100){
            history[head]={tick,value};
            head=(head+1)%49;
            samples=min(samples+1,49);
        }else samples=head=0;
        inputUnlock();
    }
    int alarm=alarmMinute.load();
    if(alarm<0 || !clock_set)return;
    time_t epoch=time(nullptr);
    tm t{};
    if(!gmtime_r(&epoch,&t) || t.tm_year<124 || t.tm_year>199)return;
    t=ultraLocal(t);
    static int lastDay=-1;
    int day=t.tm_year*400+t.tm_yday;
    if(lastDay!=day && t.tm_hour*60+t.tm_min==alarm){
        lastDay=day;ringSince=tick;
        ringing.store(true);
        if(!isSleeping)wakeUpScreen();
        else AnyKeyPress=true;
    }
    if(ringing.load()){
        if(tick-ringSince>60000){ultraSilence();return;}
        previousMillis=tick;
        ultraHapticTick();
    }
}
bool ultraShowAlarm(){
    if(!ringing.load())return false;
    displayInfo("Wecker "+hhmm(alarmMinute.load())+"   Tippen zum Stoppen",false);
    while(ringing.load() && !ultraStopping()){
        if(check(AnyKeyPress)){ultraSilence();break;}
        delay(20);
    }
    inputLock();
    touchPoint.Clear();EscPress=false;SelPress=false;
    NextPress=false;PrevPress=false;NextPagePress=false;PrevPagePress=false;
    inputUnlock();
    return true;
}
static bool storeNumber(const char *key,int value){
    Preferences p;
    bool ok=p.begin("ultra-ui",false) && p.putInt(key,value)==4;
    p.end();
    if(!ok)displayError("Speicherfehler",true);
    return ok;
}
static int pickNumber(int count,const char *title,int initial){
    std::vector<Option> v;
    for(int i=0;i<count;i++)v.emplace_back((i<10?String("0"):String(""))+String(i),[](){});
    return loopOptions(v,MENU_TYPE_SUBMENU,title,initial);
}
static void setAlarm(){
    std::vector<Option> v;
    v.emplace_back("Zeit wählen",[](){
        int old=alarmMinute.load();
        if(old<0)old=420;
        int h=pickNumber(24,"Stunde",old/60);
        if(h<0 || ultraStopping())return;
        int m=pickNumber(60,"Minute",old%60);
        if(m>=0 && !ultraStopping() && storeNumber("alarm",60*h+m)){
            alarmMinute.store(60*h+m);
            displayInfo("Täglich "+hhmm(60*h+m),true);
        }
    });
    v.emplace_back("Aus",[](){if(storeNumber("alarm",-1)){alarmMinute.store(-1);ultraSilence();}});
    v.emplace_back("Test",[](){for(int i=0;i<3 && !ultraStopping();i++){ultraHapticTick();delay(230);}
        displayInfo(ultraHapticsEnabled?"Weckertest":"Vibration aus",true);});
    loopOptions(v,MENU_TYPE_SUBMENU,"Wecker");
}
static void batteryLog(){
    Sample copy[49];
    inputLock();
    int count=samples;
    for(int i=0;i<count;i++)copy[i]=history[(head+48-i)%49];
    inputUnlock();
    if(!count){displayInfo("Verlauf ab Akkubetrieb",true);return;}
    std::vector<Option> rows;
    for(int i=0;i<count;i++)rows.emplace_back(String((millis()-copy[i].when)/60000)+" min: "+String(copy[i].percent)+" %",[](){});
    loopOptions(rows,MENU_TYPE_SUBMENU,"Akku vor");
}
void ultraLiriRemote(); // ultra_remote.inc
static String piStatus(){
    if(!WiFi.isConnected())return "WLAN nicht verbunden";
    IPAddress ip;
    if(!WiFi.hostByName("pi.hole",ip))return "pi.hole nicht gefunden";
    if(!(ip[0]==10 || (ip[0]==192 && ip[1]==168) || (ip[0]==172 && ip[1]>=16 && ip[1]<=31)))
        return "Keine lokale Adresse";
    WiFiClient c;
    if(!c.connect(ip,80,1200))return "DNS erreichbar, API offline";
    c.print("GET /api/dns/blocking HTTP/1.0\r\nHost: pi.hole\r\nConnection: close\r\n\r\n");
    String reply;reply.reserve(1400);
    uint32_t start=millis();
    while((c.connected() || c.available()) && reply.length()<1400 && millis()-start<2200 && !ultraStopping()){
        if(c.available())reply+=char(c.read());
        else delay(10);
    }
    c.stop();
    int status=reply.substring(9,12).toInt();
    if(status==401 || status==403)return "Erreichbar, Login nötig";
    if(status==301 || status==302 || status==308)return "Erreichbar, Umleitung";
    int body=reply.indexOf("\r\n\r\n");
    if(status==200 && body>=0){
        JsonDocument doc;
        if(!deserializeJson(doc,reply.c_str()+body+4)){
            if(doc["blocking"]=="enabled")return "Filter aktiv";
            if(doc["blocking"]=="disabled")return "Filter aus";
        }
    }
    return "DNS erreichbar, Status unbekannt";
}
extern void ultraPictures();
extern void ultraColours();
// E5/E6: Zifferblatt-Stil und Ruheuhr-Motiv (sparkUI2 face/dim). Speichert nur dieses Feld,
// Farben/Bilder bleiben. Fehlt die Szene auf der SD -> Zeit auf Schwarz, Wahl bleibt.
static const char *const kFaceNames[]={"Lirifee","Horizont","Orbit","Flux","Nova"};
static const char *const kDimNames[]={"Automatisch","Lirifee","Mondfee","Sternflug","Horizont","Orbit","Flux","Nova","Schwarz"};
static void ultraFacePick(){
    const auto cur=SparkUI::current();
    std::vector<Option> v;
    for(int i=0;i<SparkUI::Faces;i++) v.emplace_back(kFaceNames[i],[](){},cur.face==i);
    const int pick=loopOptions(v,MENU_TYPE_SUBMENU,"Zifferblatt",cur.face);
    if(pick<0 || pick>=SparkUI::Faces || pick==cur.face) return;
    auto s=SparkUI::current(); s.face=pick; SparkUI::save(s);
}
static void ultraDimPick(){
    const auto cur=SparkUI::current();
    // Anzeige wie Vorlage (Automatisch, Lirifee, Schwarz, Mondfee, Sternflug, Horizont…Nova), gespeichert wird die dim-Nummer.
    static const uint8_t order[SparkUI::Dims]={0,1,8,2,3,4,5,6,7};
    std::vector<Option> v; int at=0;
    for(int i=0;i<SparkUI::Dims;i++){ v.emplace_back(kDimNames[order[i]],[](){},cur.dim==order[i]); if(cur.dim==order[i])at=i; }
    const int pick=loopOptions(v,MENU_TYPE_SUBMENU,"Ruheuhr",at);
    if(pick<0 || pick>=SparkUI::Dims || order[pick]==cur.dim) return;
    auto s=SparkUI::current(); s.dim=order[pick]; SparkUI::save(s);
}
void ultraEnergyScreen();   // ultra_energy.inc (E3: Akkutest moved from Schnellzugriff to System)
static void ultraPickType(bool digits){
    const char *key=digits?"dialFont":"menuFont";
    const uint8_t active=digits?UltraType::digitId:UltraType::menuId;
    std::vector<Option> rows;
    if(digits)rows.emplace_back("Automatisch",[](){},active==0);
    for(const auto *name:UltraType::names)rows.emplace_back(name,[](){},rows.size()==active);
    const int pick=loopOptions(rows,MENU_TYPE_SUBMENU,digits?"Ziffernschrift":"Menüschrift",active);
    if(pick<0 || pick>=int(rows.size()) || pick==active || returnToMenu || ultraStopping())return;
    Preferences prefs;
    const bool ok=prefs.begin("ultra-ui",false) && prefs.putUChar(key,uint8_t(pick))==1;
    prefs.end();
    if(!ok){displayError("Speichern fehlgeschlagen",true);return;}
    if(digits)UltraType::digitId=pick;else UltraType::menuId=pick;
}
static void ultraTypeMenu(){
    int at=0;
    while(!returnToMenu && !ultraStopping()){
        const int d=UltraType::digitId;
        std::vector<Option> rows={
            {String("Menü: ")+UltraType::names[UltraType::menuId],[](){}},
            {String("Ziffern: ")+(d?UltraType::names[d-1]:"Automatisch"),[](){}}};
        at=loopOptions(rows,MENU_TYPE_SUBMENU,"Schrift",at);
        if(at<0 || at>1 || returnToMenu || ultraStopping())break;
        ultraPickType(at==1);
    }
}
void ultraExtras(std::vector<Option> &v){
    // E4: Design › Bilder / Farben · E5/E6: Zifferblatt und Ruheuhr-Motiv.
    {
        const auto &d=SparkUI::current();
        v.emplace_back(String("Zifferblatt: ")+kFaceNames[d.face<SparkUI::Faces?d.face:0],ultraFacePick);
        v.emplace_back(String("Ruheuhr-Motiv: ")+kDimNames[d.dim<SparkUI::Dims?d.dim:0],ultraDimPick);
    }
    v.emplace_back("Bilder",ultraPictures);
    v.emplace_back("Farben",ultraColours);
    v.emplace_back("Schrift",ultraTypeMenu);
    int alarm=alarmMinute.load();
    v.emplace_back(alarm<0?String("Wecker: Aus"):"Wecker "+hhmm(alarm),setAlarm);
    v.emplace_back("Akkuverlauf",batteryLog);
    v.emplace_back("Akkutest",ultraEnergyScreen);
    // E3c: Liri → Werkzeuge + Bluetooth, Pi-hole → WLAN › Netzwerkstatus (ultraModuleExtras).
}
// E3c · entries other Bruce menus add on the watch (one implementation, several ways in).
// S21 (DIENSTPFADE «Zwei bestehende Probleme»): recordings can lie on the card or in the watch memory; a
// missing folder or card is said plainly instead of silently showing the root.
static void ultraBrowseFolder(const char *folder,const char *ext){
    auto browse=[&](FS &fs,const char *start){
        LoopSdCtx ctx;
        ctx.floor=start;
        ctx.missingHint=String(start)+" fehlt - SD-Wurzel";
        ctx.othersRow=true;
        loopSD(fs,false,ext,start,false,&ctx);
    };
    int index=0;
    while(!returnToMenu && !ultraStopping()){
        const bool card=setupSdCard(),onCard=card && SD.exists(folder),inside=LittleFS.exists(folder);
        if(onCard && !inside){browse(SD,folder);return;}
        std::vector<Option> o;std::vector<int> id;
        auto row=[&](int k,const char *t){o.push_back({t,[](){}});id.push_back(k);};
        if(onCard)row(0,"SD-Karte");
        if(inside)row(1,"Uhr-Speicher");
        if(!card)row(2,"Erneut pr\xC3\xBC" "fen");
        else if(!onCard)row(3,"Andere Ordner");
        row(4,"Zur\xC3\xBC" "ck");
        index=loopOptions(o,MENU_TYPE_SUBMENU,!card?"Keine SD-Karte":inside?"Aufnahmen":"Noch keine Dateien",min<int>(index,int(o.size())-1));
        if(index<0 || returnToMenu)return;
        const int k=id[index];
        if(k==0)browse(SD,folder);
        else if(k==1)browse(LittleFS,folder);
        else if(k==3)browse(SD,"/");
        else if(k==4)return;
    }
}
void ultraModuleExtras(const char *menu,std::vector<Option> &v){
    const String m=menu;
    if(m=="Others"){
        int alarm=alarmMinute.load();
        v.emplace_back(alarm<0?String("Wecker: Aus"):"Wecker "+hhmm(alarm),setAlarm);
        v.emplace_back("Liri-Fernbedienung",ultraLiriRemote);
    }else if(m=="BLE"){
        v.emplace_back("Liri-Fernbedienung",ultraLiriRemote);
    }else if(m=="WiFi"){
        v.emplace_back("Netzwerkstatus",[](){String result=piStatus();if(!ultraStopping())displayInfo(result,true);});
    }else if(m=="GPS"){
        v.emplace_back("Tracks",[](){ultraBrowseFolder("/BruceGPS","GPX");});
        v.emplace_back("CSV-Dateien",[](){ultraBrowseFolder("/BruceWardriving","CSV");});
    }else if(m=="Mic"){
        v.emplace_back("Aufnahmen",[](){ultraBrowseFolder("/BruceMIC","WAV");});
    }
}
