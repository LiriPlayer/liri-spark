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
static void liriRemote(){
    HIDInterface *remote=hid_ble;
    safeCleanupDuckyBLE(remote);
    ducky_startKb(remote,true,1);
    if(!remote)return;
    RunningActivity live(Activity::Liri);
    ultraFrameKeep(); // the remote menu is a running session, not a submenu
    ultraToolStatus("koppeln");
    displayInfo("Liri: Bluetooth koppeln",false);
    uint32_t start=millis();
    while(!remote->isConnected() && !ultraStopping() && !check(EscPress) && millis()-start<45000) delay(25);
    int index=0;
    while(remote->isConnected() && index>=0 && !ultraStopping()){
        BLEConnected=true;
        ultraToolStatus("verbunden");
        std::vector<Option> rows;
        for(const char *label:{"Start / Pause","Stopp","Zurück","Weiter","Leiser","Lauter"})
            rows.emplace_back(label,[](){});
        index=loopOptions(rows,MENU_TYPE_SUBMENU,"Liri Bluetooth",index);
        if(!remote->isConnected() || ultraStopping())break;
        switch(index){
            case 0: remote->press(KEY_MEDIA_PLAY_PAUSE);break;
            case 1: remote->press(KEY_MEDIA_STOP);break;
            case 2: remote->press(KEY_MEDIA_PREVIOUS_TRACK);break;
            case 3: remote->press(KEY_MEDIA_NEXT_TRACK);break;
            case 4: remote->press(KEY_MEDIA_VOLUME_DOWN);break;
            case 5: remote->press(KEY_MEDIA_VOLUME_UP);break;
        }
        remote->releaseAll();
    }
    safeCleanupDuckyBLE(remote);
}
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
extern String ultraPicFaceLabel();
extern String ultraPicStartLabel();
extern void ultraPicMenuFace();
extern void ultraPicMenuStart();
void ultraExtras(std::vector<Option> &v){
    v.emplace_back("Zifferblatt",[](){
        const int faceStyle=SparkUI::current().minutes;
        std::vector<Option> styles={{"Klassisch",[](){},faceStyle==0},{"Minutenleiste",[](){},faceStyle==1},
                                    {ultraPicFaceLabel(),[](){}}};
        int pick=loopOptions(styles,MENU_TYPE_SUBMENU,"Zifferblatt",faceStyle);
        if(pick>=0 && pick<=1 && pick!=faceStyle && !ultraStopping()){
            auto s=SparkUI::current();
            s.minutes=pick;
            SparkUI::save(s);
        }
        if(pick==2)ultraPicMenuFace();
    });
    v.emplace_back(ultraPicStartLabel(),ultraPicMenuStart);
    int alarm=alarmMinute.load();
    v.emplace_back(alarm<0?String("Wecker: Aus"):"Wecker "+hhmm(alarm),setAlarm);
    v.emplace_back("Akkuverlauf",batteryLog);
    v.emplace_back("Liri",liriRemote);
    v.emplace_back("Pi-hole",[](){String result=piStatus();if(!ultraStopping())displayInfo(result,true);});
}
