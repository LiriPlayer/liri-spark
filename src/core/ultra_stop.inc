#include <atomic>
#include "ultra_activity.h"
void ultraOverlayOpen();
#include <esp32-hal-bt.h>
#include <Update.h>
#include <esp_timer.h>
// eigen Build 13: Home only switches the view. A running tool keeps working
// behind the watch face (overlay framebuffer); only an explicit hold stops
// the identified tool. If that tool never reaches its exit, an esp_timer
// restarts the watch after 20 s (Build 13e: independent of the input task).
// The rescue sets the RTC marker, so main.cpp skips boot animation, WLAN
// autostart and the startup app after that restart (no restart loop).
static constexpr uint32_t ultraHomeMark=0x554c5431;
RTC_NOINIT_ATTR static uint32_t ultraBootMark;
static bool ultraResume=false;
static std::atomic<uint32_t> stopSince{0};
extern void ultraTick();
extern void ultraSilence();
extern bool ultraRinging();
extern int ultraOverlayPaint(int mode,bool quiet,const char *name,const char *status,int hold);
extern void ultraHapticTick();
uint32_t ultraToolInstance();

// ---- eigen Build 13f: USB serial guard ----
// With the cable in a PC but no program reading COM6, the USB host stops
// picking up data. Stock HWCDC then waits up to 2 s per Serial write
// (20 x 100 ms) and 100 ms per log character, in whatever task prints:
// menu taps, the watch face painter, the input task. That was the "black
// screen, then a long wait" on the cable. The guard watches the TX ring: no
// progress for 150 ms -> wait 0 ms (output is dropped while nobody reads);
// the ring drains again -> short 10 ms wait, so a reading PC gets everything.
namespace SerialGuard {
static constexpr int txSize=ULTRA_SERIAL_BUFFER;          // set in setup() before Serial.begin()
static constexpr uint32_t flowWaitMs=10;   // host reading
static constexpr uint32_t stockWaitMs=100; // HWCDC default, only for the USB test
static volatile bool enabled=true;
static volatile bool dropping=false;
static volatile uint32_t switches=0;
static TaskHandle_t task=nullptr;
static void loop(void*){
    int last=-1; uint32_t stuckSince=0;
    for(;;){
        vTaskDelay(pdMS_TO_TICKS(50));
        if(!enabled){ last=-1; stuckSince=0; continue; }
        // 0 = ring full OR the lock is held by a blocked writer: never progress,
        // and never the base for the next comparison (13f test: that flapped).
        const int fr=Serial.availableForWrite();
        const bool progress=fr>=txSize-64 || (fr>0 && last>0 && fr>last);
        if(fr>0) last=fr;
        if(progress){
            stuckSince=0;
            if(dropping){ Serial.setTxTimeoutMs(flowWaitMs); dropping=false; switches++; }
            continue;
        }
        const uint32_t now=millis();
        if(!stuckSince) stuckSince=now|1u;
        else if(!dropping && now-stuckSince>=150){ dropping=true; Serial.setTxTimeoutMs(0); switches++; }
    }
}
static void start(){
    Serial.setTxTimeoutMs(flowWaitMs);
    if(!task) xTaskCreatePinnedToCore(loop,"UltraSerialGuard",2048,nullptr,2,&task,0);
}
// USB test "nav txtest <s>": after <s> seconds (time to close COM6) a helper
// task times Serial lines and log lines; "nav txresult" reports it.
struct TestResult{volatile bool done=false,running=false; int lines=0,logs=0; uint32_t lineMs=0,lineMax=0,logMs=0; bool dropStart=false,dropEnd=false,guard=true;};
static TestResult result;
static int testDelay=3;
static void testTask(void*){
    vTaskDelay(pdMS_TO_TICKS(testDelay*1000));
    TestResult r; r.running=true; r.guard=enabled; r.dropStart=dropping;
    static const char pad[]="................................................................................";
    const uint32_t t0=millis();
    for(int i=0;i<40 && millis()-t0<12000;i++){
        const uint32_t a=millis();
        Serial.printf("[TxTest] line %02d %s\n",i,pad);
        const uint32_t d=millis()-a; r.lineMax=max(r.lineMax,d); r.lines++;
    }
    r.lineMs=millis()-t0;
    const uint32_t t1=millis();
    for(int i=0;i<5 && millis()-t0<20000;i++){ log_e("[TxTest] log %d %s",i,pad); r.logs++; }
    r.logMs=millis()-t1;
    r.dropEnd=dropping; r.running=false; r.done=true;
    result=r;
    vTaskDelete(nullptr);
}
static void test(int seconds){
    testDelay=max(1,min(30,seconds));
    result=TestResult(); result.running=true;
    xTaskCreatePinnedToCore(testTask,"UltraTxTest",3072,nullptr,1,nullptr,1);
    Serial.printf("[TxTest] armed, starts in %d s\n",testDelay);
}
static void report(){
    const TestResult r=result;
    Serial.printf("[TxTest] done=%d guard=%d lines=%d lineMs=%lu lineMax=%lu logs=%d logMs=%lu dropStart=%d dropEnd=%d | now dropping=%d switches=%lu\n",
                  (int)r.done,(int)r.guard,r.lines,(unsigned long)r.lineMs,(unsigned long)r.lineMax,r.logs,(unsigned long)r.logMs,
                  (int)r.dropStart,(int)r.dropEnd,(int)dropping,(unsigned long)switches);
}
static void setEnabled(bool on){
    enabled=on; dropping=false;
    Serial.setTxTimeoutMs(on?flowWaitMs:stockWaitMs);
    Serial.printf("[TxGuard] %s\n",on?"on":"off (stock 100 ms)");
}
} // namespace SerialGuard
void ultraSerialGuardStart(){SerialGuard::start();}
void ultraSerialTest(int seconds){SerialGuard::test(seconds);}
void ultraSerialReport(){SerialGuard::report();}
void ultraSerialGuard(bool on){SerialGuard::setEnabled(on);}

volatile bool ultraCore0Busy=false;   // E1: a gapless recording owns core 0
namespace Session {
// Frames of the loop task. 'M' menu, 'T' tool callback, 'W' callback that is
// currently only showing a menu (wrapper or a tool's own setup dialog).
static constexpr int maxFrames=24;
struct Frame{char kind; bool keep; uint32_t id; uint32_t since; char name[28];};
static Frame frames[maxFrames];
static volatile int depth=0;
static uint32_t nextId=1;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static char status[32]="";
// Overlay: 0 off, 1 watch face, 2 hold bar, 3 modules, 4 actions, 5 switch, 6 confirm.
static volatile int mode=0;
static volatile int hold=-1;          // -1 none, 0..1000 progress, 1001 stopping, 1002 failed, 1003 restarting
static volatile bool dirty=false;
static volatile bool urgent=false;    // FF17: the dimmed face must not wait 15 s for this status
static volatile bool attention=false; // a tool (alarm / finished timer) demands its own view: no auto overlay
static volatile uint32_t stopTarget=0;
static volatile bool naturalEnd=false;
static TaskHandle_t painter=nullptr;
static TaskHandle_t painter1=nullptr;  // E1: same painter on core 1, only while core 0 belongs to a recording
static volatile uint32_t restartAt=0;   // millis() of the planned rescue restart (hold 1002)
static volatile uint32_t hintUntil=0;   // 13f: short tap on "Stopp" -> "Halten = beenden" for 2 s

static int toolIndex(){ // innermost frame that is really running
    for(int i=min((int)depth,maxFrames)-1;i>=0;i--) if(frames[i].kind=='T') return i;
    return -1;
}
static volatile bool lifted=false;   // B5: arm raised while dimmed -> bright face for 5 s
static void wake(){dirty=true; if(painter) xTaskNotifyGive(painter); if(painter1) xTaskNotifyGive(painter1);}

static volatile bool painting0=false;   // FF17: the painter of core 0 is at work
static void paintTask(void*){
    int lastMode=0,lastHold=-2,lastLeft=-1; bool lastQuiet=false,lastHint=false; uint32_t lastSecond=0,lastPaint=0,nextMinute=0;
    for(;;){
        ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(500));
        struct Mark{const bool on=xPortGetCoreID()==0;Mark(){if(on)painting0=true;}~Mark(){if(on)painting0=false;}} mark;
        if((xPortGetCoreID()==1)!=ultraCore0Busy){lastMode=0;continue;}   // the other painter is on duty
        const int m=mode;
        // Only this task switches the panel (13e): show() just sets the mode, so the
        // input task never waits for the display mutex and both cannot race.
        if(!m){if(canvasOverlayShown()) canvasOverlayShow(false); lastMode=0; continue;}
        // Taken before the status is copied: a change in between paints once more instead of getting lost.
        const bool changed=dirty,fast=urgent;dirty=false;urgent=false;
        char name[28]="",line[40]="";
        uint32_t since=0;
        portENTER_CRITICAL(&mux);
        int t=toolIndex();
        if(t>=0){memcpy(name,frames[t].name,sizeof(name));since=frames[t].since;}
        if(status[0]) strlcpy(line,status,sizeof(line));
        if(t<0) for(int i=min((int)depth,maxFrames)-1;i>=0;i--) if(frames[i].kind=='W'){ // waits in its own menu
            memcpy(name,frames[i].name,sizeof(name)); strlcpy(line,"Fertig",sizeof(line)); break;
        }
        portEXIT_CRITICAL(&mux);
        if(!name[0]) strcpy(name,"Tool");
        const uint32_t secs=since?(millis()-since)/1000:0;
        const bool quiet=dimmer && !lifted;
        if(!line[0] && t>=0){
            if(secs>=3600) snprintf(line,sizeof(line),"%lu:%02lu h",(unsigned long)(secs/3600),(unsigned long)(secs/60%60));
            else if(quiet) snprintf(line,sizeof(line),"%lu min",(unsigned long)(secs/60)); // dimmed: minute cadence
            else snprintf(line,sizeof(line),"%02lu:%02lu",(unsigned long)(secs/60),(unsigned long)(secs%60));
        }
        const int h=hold;
        int left=-1;
        if(h==1001) strcpy(line,"Wird beendet...");
        if(h==1002){ // tool hangs: honest countdown, BOOT changes nothing any more
            left=max(1,(int)((int32_t(restartAt-millis())+999)/1000));
            snprintf(line,sizeof(line),"Neustart in %d s",left);
        }
        if(h==1003) strcpy(line,"Neustart...");
        const uint32_t hu=hintUntil;
        const bool hint=hu && h<0 && !quiet && int32_t(hu-millis())>0;
        if(hint) strcpy(line,"Halten = beenden");
        // Bright: seconds. Dimmed: exactly at the full minute, a status change at most
        // every 15 s, so a background timer cannot force a repaint every second.
        const bool structural=(m!=lastMode || h!=lastHold || quiet!=lastQuiet || hint!=lastHint);
        const uint32_t nowMs=millis();
        bool due;
        if(h==1002) due=left!=lastLeft;
        else if(quiet) due=(m==1 && nextMinute && int32_t(nowMs-nextMinute)>=0) || (changed && nowMs-lastPaint>=(fast?1000u:15000u));
        else due=((m==1 || m==4) && secs!=lastSecond);
        if(!structural && !due && !(changed && !quiet)){if(changed)dirty=true;if(fast)urgent=true;continue;}
        const int sec=ultraOverlayPaint(m,quiet,name,line,h);
        nextMinute=sec>=0?millis()+uint32_t(60-sec)*1000UL+100:0;
        if(mode && !canvasOverlayShown() && !canvasOverlayShow(true)){mode=0;Serial.println("[Home] overlay failed");}
        lastMode=m;lastHold=h;lastQuiet=quiet;lastSecond=secs;lastLeft=left;lastPaint=millis();lastHint=hint;
    }
}
static void ensurePainter(){
    if(!painter) xTaskCreatePinnedToCore(paintTask,"UltraOverlay",6144,nullptr,1,&painter,0);
    if(ultraCore0Busy && !painter1) xTaskCreatePinnedToCore(paintTask,"UltraOverlay1",6144,nullptr,1,&painter1,1);
}
// FF17: before a task that hardly ever pauses starts on core 0. A painter caught there would keep the display lock.
static void claimCore0(){
    ultraCore0Busy=true;
    if(mode)ensurePainter();
    for(int i=0;i<1500 && painting0;++i)delay(1);
    wake();
}
static void show(int m){
    // The painter draws first and only then switches the panel over, so a
    // stale overlay buffer never flashes. It also hides the overlay (mode 0).
    // Never paint or switch the panel from the input task.
    ensurePainter();
    if(painter){mode=m;wake();}
}

// ---- rescue (esp_timer task): a stopped tool that never exits ----
// Runs outside the input task, so a hung tool holding I2C, a lock or the display
// mutex cannot block it. Stage 1 at 10 s: countdown; stage 2 at 20 s: "Neustart..."
// for 400 ms, then restart.
static esp_timer_handle_t rescueTimer=nullptr;
static volatile uint32_t rescueTarget=0;
static volatile uint8_t rescueStage=0;
static void rescueFire(void*){
    const uint32_t id=rescueTarget;
    if(!id || stopTarget!=id || ultraToolInstance()!=id){rescueStage=0;return;}
    if(rescueStage==1){
        restartAt=millis()+10000;
        hold=1002; rescueStage=2;
        if(!mode) show(2); else wake();
        Serial.println("[Session] stop failed, restart in 10 s");
        esp_timer_start_once(rescueTimer,10000000ULL);
    } else if(rescueStage==2){
        ultraBootMark=ultraHomeMark; // next boot: no animation, WLAN autostart or startup app
        hold=1003; rescueStage=3; wake();
        Serial.println("[Session] stop timeout -> restart");
        esp_timer_start_once(rescueTimer,400000ULL);
    } else {
        Serial.flush();
        ESP.restart();
    }
}
static void armRescue(uint32_t id){
    if(!rescueTimer){
        const esp_timer_create_args_t a{.callback=rescueFire,.arg=nullptr,.dispatch_method=ESP_TIMER_TASK,.name="ultraRescue",.skip_unhandled_events=true};
        if(esp_timer_create(&a,&rescueTimer)!=ESP_OK){rescueTimer=nullptr;Serial.println("[Session] rescue timer failed");return;}
    }
    esp_timer_stop(rescueTimer); // not running is fine
    rescueTarget=id; rescueStage=1;
    esp_timer_start_once(rescueTimer,10000000ULL);
}
static void disarmRescue(){
    rescueTarget=0; rescueStage=0;
    if(rescueTimer) esp_timer_stop(rescueTimer);
}
} // namespace Session

#include "ultra_activity.inc"

// ---- frames (loop task only) ----
void ultraFramePush(bool tool,const char *name){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    if(depth<maxFrames){
        // A callback that opens a menu is not running work while it waits.
        if(!tool && depth>0 && frames[depth-1].kind=='T' && !frames[depth-1].keep) frames[depth-1].kind='W';
        Frame &f=frames[depth];
        f.kind=tool?'T':'M'; f.keep=false; f.id=tool?nextId++:0; f.since=millis();
        strlcpy(f.name,name?name:"",sizeof(f.name));
        if(tool) status[0]=0;
    }
    depth++;
    portEXIT_CRITICAL(&mux);
    if(!tool && mode) wake(); // U27 (4): e.g. a scan finished behind the face and shows its list
}
void ultraFramePop(){
    using namespace Session;
    bool ended=false;
    portENTER_CRITICAL(&mux);
    if(depth>0){
        depth--;
        if(depth<maxFrames){
            const char k=frames[depth].kind;
            if(k=='T'||k=='W') status[0]=0;
            if(k=='M' && depth>0 && frames[depth-1].kind=='W') frames[depth-1].kind='T';
            ended=(k=='T') && toolIndex()<0;
        }
    }
    portEXIT_CRITICAL(&mux);
    if(ended){
        ultraActivityEnd();
        hintUntil=0;
        disarmRescue();
        if(stopTarget){ Serial.println("[Session] stopped"); ultraHapticTick(); }
        else if(mode) naturalEnd=true; // finished behind the face: unwind to the real face
        stopTarget=0;
        attention=false; // the tool that asked for the screen is gone
        wake();
    }
}
String ultraMenuOwner(){
    using namespace Session;
    char name[28]="";
    portENTER_CRITICAL(&mux);
    for(int i=min((int)depth,maxFrames)-1;i>=0 && !name[0];i--) if(frames[i].kind!='M') memcpy(name,frames[i].name,sizeof(name));
    portEXIT_CRITICAL(&mux);
    return String(name);
}
// A tool that runs its own menu loop (e.g. Liri remote) stays a session.
void ultraFrameKeep(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    for(int i=min((int)depth,maxFrames)-1;i>=0;i--) if(frames[i].kind=='T'||frames[i].kind=='W'){frames[i].keep=true;frames[i].kind='T';break;}
    portEXIT_CRITICAL(&mux);
}
uint32_t ultraToolInstance(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    int t=toolIndex(); uint32_t id=t>=0?frames[t].id:0;
    portEXIT_CRITICAL(&mux);
    return id;
}
bool ultraToolRunning(){return ultraToolInstance()!=0;}
// 13f: inside a tool or a menu a tool opened (frames 'T'/'W'), for the 1 min dim time.
bool ultraInApp(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    bool app=false;
    for(int i=min((int)depth,maxFrames)-1;i>=0 && !app;i--) app=frames[i].kind=='T'||frames[i].kind=='W';
    portEXIT_CRITICAL(&mux);
    return app;
}
void ultraToolStatus(const char *s){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    strlcpy(status,s?s:"",sizeof(status));
    portEXIT_CRITICAL(&mux);
    if(mode) wake();
}
void ultraToolNews(const char *s){Session::urgent=true;ultraToolStatus(s);}
void ultraCore0Claim(){Session::claimCore0();}
bool ultraOverlayActive(){return Session::mode==1;}
bool ultraOverlayBusy(){return Session::mode!=0;}
void ultraOverlayLift(bool on){if(Session::lifted!=on){Session::lifted=on;if(Session::mode)Session::wake();}}

// ---- requests (input task, serial) ----
void ultraRequestHome(){
    if(ultraRinging()){ultraSilence();return;}
    if(ultraToolRunning()){
        if(Session::mode!=1) Serial.println("[Home] face over running tool");
        if(Session::hold>=0 && Session::hold<=1000) Session::hold=-1;
        Session::attention=false; // explicit face request wins over a tool demand
        Session::show(1);
        return;
    }
    // Only menus are open: unwind them, nothing to stop.
    uint32_t empty=0;
    stopSince.compare_exchange_strong(empty,millis()|1u);
    returnToMenu=true;
}
void ultraOverlayOpen(){
    if(!Session::mode || Session::hold>1000 || !ultraInApp()) return; // also a tool waiting in its own menu
    Serial.println("[Home] open tool");
    Session::attention=false;
    Session::hold=-1;
    Session::show(0);
    previousMillis=millis();
}
// POWER (upper) short: toggle between the running tool and the watch face.
void ultraToggleHome(){
    if(ultraRinging()){ultraSilence();return;}
    if(ultraInApp() && Session::mode==1){ ultraOverlayOpen(); return; } // face is up -> back into the tool
    ultraRequestHome(); // otherwise show the face (or unwind menus)
}
// BOOT hold progress: -1 cancel, 0..1000. Shown over the face or the tool view.
void ultraHoldProgress(int permille){
    using namespace Session;
    if(hold>1000) return; // stopping / rescue countdown: BOOT changes nothing
    if(permille<0){
        if(hold<0) return;
        hold=-1;
        if(mode==2) show(0); else wake();
        return;
    }
    hold=min(1000,permille);
    if(!mode) show(2); else wake();
}
// A short tap on Stopp in the menu only explains the hold.
void ultraStopHint(){
    if(Session::mode<LiveUI::modules || Session::hold>=0) return;
    Session::hintUntil=millis()+2000;
    Session::wake();
}
bool ultraRequestStop(uint32_t instance){
    using namespace Session;
    if(!instance || instance!=ultraToolInstance()){ultraHoldProgress(-1);return false;}
    if(stopTarget==instance && hold>1000) return true; // already stopping: keep the countdown
    if(Update.isRunning()){ultraToolStatus("Wird abgeschlossen");return false;}
    Serial.printf("[Session] stop %lu\n",(unsigned long)instance);
    portENTER_CRITICAL(&mux);
    const int t=toolIndex();
    if(t<0 || frames[t].id!=instance){portEXIT_CRITICAL(&mux);return false;}
    menuAfterStop=mode>=LiveUI::modules;
    switchTo=mode==LiveUI::change ? view.target : -1;
    stopTarget=instance;
    portEXIT_CRITICAL(&mux);
    hold=1001;
    if(!mode) show(2); else wake();
    stopSince.store(millis()|1u);
    returnToMenu=true;
    armRescue(instance);
    return true;
}
bool ultraStopping(){return stopSince.load()!=0;}

void ultraUsbWatch();   // ultra_sleep.inc
static void ultraService(){
    ultraUsbWatch();
    using namespace Session;
    // The hang escalation (countdown, restart) lives in the rescue esp_timer.
    // Here only the tool's own exit path is asked again and again.
    uint32_t start=stopSince.load();
    if(start){
        returnToMenu=true;
        if(stopTarget){
            // Most loops only test EscPress. Keep the screen awake for the countdown.
            if(!EscPress){EscPress=true;AnyKeyPress=true;}
            previousMillis=millis();
        } else if(int32_t(millis()-start)>10000){
            // A menu that never returns: give up quietly instead of restarting.
            Serial.println("[Home] unwind timeout");
            stopSince.store(0); returnToMenu=false;
        }
    }
    ultraTick();
    if(naturalEnd){
        naturalEnd=false;
        uint32_t empty=0;
        stopSince.compare_exchange_strong(empty,millis()|1u);
    }
}
bool ultraFinishHome(){
    if(!ultraStopping())return false;
    inputLock();
    stopSince.store(0);
    Session::disarmRescue();
    Session::stopTarget=0;
    Session::hold=-1;
    Session::attention=false;
    forceMenuOption=-1;
    EscPress=false;
    SelPress=false;
    AnyKeyPress=false;
    SerialCmdPress=false;
    touchPoint.Clear();
    returnToMenu=false;
    previousMillis=millis();
    inputUnlock();
    if(!isSleeping)wakeUpScreen();
    Serial.println("[Home] face");
    return true;
}
// Called after the real face was drawn into the main canvas.
void ultraOverlayEnd(){
    if(!Session::mode || ultraToolRunning()) return;
    Session::hold=-1;
    Session::show(0);
}
// A tool needs the screen (alarm, finished timer). Keep its own view in front and
// block the auto overlay, so a re-dim cannot hide a firing alarm behind the face.
void ultraToolAttention(){
    ultraActivityEnd();
    Session::attention=true;
    Session::hold=-1;
    if(Session::mode) Session::show(0);
    dimmer=false;
    previousMillis=millis();
    if(!isSleeping) wakeUpScreen();
}
bool ultraToolAttentionActive(){return Session::attention;}
void ultraSessionInfo(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    int t=toolIndex();
    char name[28]=""; uint32_t id=0,since=0;
    if(t>=0){memcpy(name,frames[t].name,sizeof(name));id=frames[t].id;since=frames[t].since;}
    char kinds[maxFrames+1]; int d=min((int)depth,maxFrames);
    for(int i=0;i<d;i++)kinds[i]=frames[i].kind;
    kinds[d]=0;
    char st[32]; strlcpy(st,status,sizeof(st));
    portEXIT_CRITICAL(&mux);
    const auto v=ultraView();
    Serial.printf("[Live] kind=%u page=%d awake=%d paused=%d target=%d\n",(unsigned)v.kind,v.page,v.awake,v.paused,v.target);
    Serial.printf("[Session] frames=%s tool=%s id=%lu age=%lus status=%s overlay=%d hold=%d stopping=%d dim=%d\n",
                  kinds,name,(unsigned long)id,(unsigned long)(since?(millis()-since)/1000:0),st,
                  (int)mode,(int)hold,(int)ultraStopping(),(int)dimmer);
}
