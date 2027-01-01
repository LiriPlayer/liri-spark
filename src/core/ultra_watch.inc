// T-Watch Ultra only. Included once from main_menu.cpp.
#include "core/settings.h"
#include "ultra_activity.h"
#include <Preferences.h>
#include <esp_heap_caps.h>
// P2 picture background (ultra_pics.cpp), global: ultra_dial.inc sits inside namespace Watch.
bool ultraPicFaceReady();
void ultraPicFaceDraw(int,int);
const uint16_t *ultraPicFacePixels(int,int);
#include "ultra_face.h"
#include "ultra_menu_ui.h"
UltraMenu::Theme ultraMenuTheme();
void ultraMenuHeader(const char*,const char*,int,int);
void *ultraPsAlloc(size_t);
void ultraPsFree(void*);

#include "ultra_raise.inc"

bool ultraHapticsEnabled = true;
volatile bool ultraSwipeEnabled = false;
volatile int ultraDragX = 0, ultraDragY = 0;
volatile bool ultraSwipeVertical = false; // E2b: axis of the last swipe (set before Next/PrevPagePress)
volatile bool ultraResting = false;
static bool ultraAlwaysOn = true;
extern void ultraHapticTick();

static void loadUltraPreferences() {
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    Preferences p;
    if (!p.begin("ultra-ui", true)) return;
    UltraType::restore(p.getUChar("menuFont",0),p.getUChar("dialFont",0));
    const bool h = p.getBool("haptic", true);
    Raise::enabled=p.getBool("liftOptIn",false);
    ultraAlwaysOn = p.getBool("ambient", true);
    p.end();
    inputLock();
    ultraHapticsEnabled = h;
    inputUnlock();
}

static void toggleUltraSetting(bool vibration) {
    const bool value = !(vibration ? ultraHapticsEnabled : ultraAlwaysOn);
    Preferences p;
    const bool ok = p.begin("ultra-ui", false) && p.putBool(vibration ? "haptic" : "ambient", value);
    p.end();
    if (!ok) { displayError("Speichern fehlgeschlagen", true); return; }
    if (vibration) {
        inputLock();
        ultraHapticsEnabled = value;
        inputUnlock();
        if (value) ultraHapticTick();
    } else ultraAlwaysOn = value;
}

void ultraSettings(std::vector<Option> &list) {
    loadUltraPreferences();
    list.emplace_back(ultraHapticsEnabled ? "Vibration: Ein" : "Vibration: Aus",
                      [](){ toggleUltraSetting(true); });
    list.emplace_back(ultraAlwaysOn ? "Ruheuhr: Ein" : "Ruheuhr: Aus",
                      [](){ toggleUltraSetting(false); });
    list.emplace_back(!Raise::enabled?"Armheben: Aus":Raise::phase.load()==Raise::Fault?"Armheben: Fehler":"Armheben: Ein", [](){
        Preferences p;
        bool ok=p.begin("ultra-ui",false) && p.putBool("liftOptIn",!Raise::enabled);
        p.end();
        if(!ok) { displayError("Speichern fehlgeschlagen",true);return; }
        Raise::setEnabled(!Raise::enabled);
    });
    list.emplace_back(bruceConfig.dimmerSet?String("Auszeit: ")+String(bruceConfig.dimmerSet)+" s":String("Auszeit: Aus"), [](){ setDimmerTimeMenu(); });
}

#include "ultra_extra.inc"
#include "ultra_colors.inc"
#include "ultra_energy.inc"
#include "ultra_sleep.inc"
#include "ultra_usbdrive.inc"
#include "ultra_shortcuts.inc"

extern void ultraText(const String &,int,int,int,uint16_t,uint16_t);
extern void ultraPaintNav(bool paging,int drag,bool clock);
extern int ultraNavPage,ultraNavPages;
extern int ultraNavHit(int x,int y);
#include "ultra_sub.inc"
namespace Watch {
constexpr uint16_t black = 0, white = 0xffff, mint = 0x7739, orange = 0xfcaa;
constexpr uint16_t slate = 0x10e5, sea = 0x1145, muted = 0xa598;
constexpr int perPage = 6;

static void text(const String &s, int x, int y, int size, uint16_t col) {
    tft.setTextSize(size);
    tft.setTextColor(col);
    tft.drawCentreString(s, x, y, 1);
}

#include "ultra_dial.inc"

// Raster and hit targets are computed together for both panel orientations.
static void icon(int id,int x,int y,uint16_t c,uint16_t fill) {
    auto line=[&](int a,int b,int d,int e) {
        tft.drawLine(x+a,y+b,x+d,y+e,c);
        tft.drawLine(x+a+1,y+b,x+d+1,y+e,c);
    };
    switch(id) {
        case 0:
            for(int r=8;r<=24;r+=8) tft.drawArc(x,y+12,r,r-2,135,225,c,fill);
            tft.fillCircle(x,y+12,3,c); break;
        case 1:
            line(-11,-10,9,9); line(9,9,0,17); line(0,17,0,-17);
            line(0,-17,9,-9); line(9,-9,-11,10);break;
        case 2:
            tft.drawCircle(x,y,13,c); tft.drawCircle(x,y,12,c); tft.fillCircle(x,y,4,c);
            line(-18,0,-10,0);line(10,0,18,0);line(0,-18,0,-10);line(0,10,0,18);break;
        case 3:
            tft.drawRoundRect(x-18,y-12,36,24,4,c);tft.drawRect(x-12,y-6,9,8,c);
            line(-12,6,9,6);line(3,-5,11,-5);break;
        case 4:
            tft.drawRoundRect(x-17,y-9,35,23,4,c);
            tft.drawRoundRect(x-17,y-14,15,6,2,c);line(-15,-3,15,-3);break;
        case 5:
            for(int j=-1;j<=1;j++){line(-16,j*11,16,j*11);tft.fillCircle(x+(j==0?7:-6),y+j*11,5,c);}break;
        default:
            tft.drawCircle(x,y,16,c);text(String(char('A'+id-6)),x,y-7,2,c);break;
    }
}
static void grid(int selected, bool highlight,std::vector<Option> *copy=nullptr,int hide=-1) {
    auto &rows=copy?*copy:options;
    const int page=selected/perPage, count=int(rows.size()), pages=(count+5)/6;
    const int w=tftWidth;
    const auto &p=SparkUI::menu();
    const bool themed=true; // E4: no Classic menu any more
    const uint16_t colors[]={mint,0x8ddf,0xfd2d,0x873a,0xfe70,0xc59f};
    GuitionCanvasGuard frame;
    tft.fillScreen(black);
    tft.setTextDatum(TL_DATUM);
    (void)themed; (void)colors;
    // E5: Kopf «Module» mit Elternname (Vorlage home/page), Kacheln mit Strichsymbolen ohne Umriss.
    ultraNavPage=page; ultraNavPages=pages;
    ultraMenuHeader("Module",w>tftHeight?nullptr:page==0?"Meine Auswahl":"Weitere Module",pages,page); // quer: Punkte statt Elternname
    const auto theme=ultraMenuTheme();
    for(int i=0;i<count;i++) {
        auto &o=rows[i];
        o.hovered=i==selected; o.w=o.h=0;
        if(i/6!=page) continue;
        const int j=i%6;
        // E2b: same tile table as the submenus (portrait 2 x 3, landscape 3 x 2), drawing = hit test
        const auto t=UltraUI::tile(w,tftHeight,j);
        o.x=t.x;o.y=t.y;o.w=t.w;o.h=t.h;
        if(i==hide) continue; // A3: this tile hangs on the finger
        const bool focus=highlight && i==selected;
        const char *ic=UltraMenu::iconFor(o.label.c_str());
        UltraMenu::card(w>tftHeight,t.x,t.y,t.w,t.h,o.label.c_str(),ic?ic:"star",focus,w<tftHeight && (j%2),theme,0xf7df);
    }
    if(!copy) ultraPaintNav(pages>1,0,true);
    tft.setTextSize(FP);
}
#include "ultra_more.inc"
} // namespace Watch
int ultraModuleCount(){return int(Watch::modules.size());}
int ultraOrigin(){return Watch::origin;}

// Preserve the old and new tile strips only during motion. With no PSRAM
// the regular menu redraw is already complete and requires no fallback copy.
void ultraSlide(int direction) {
    static uint16_t *pages=nullptr;
    static int sign=0, savedRotation=-1, savedHeight=0;
    const int w=tftWidth, top=66, h=tftHeight-50-top;
    const int r=tft.getRotation();
    const bool vertical=(r&1)==0;
    // The canvas always stores 410 pixels per physical row. A horizontal
    // slide in landscape moves entire strips up/down through those rows.
    constexpr int stride=TFT_HEIGHT, rows=TFT_WIDTH;
    const int cols=vertical?h:w, count=vertical?w:h;
    const int x0=vertical?(r==0?stride-top-h:top):0;
    const int y0=vertical?0:(r==1?rows-top-h:top);
    auto *canvas=static_cast<Arduino_Canvas*>(tft.native());
    auto *fb=canvas?canvas->getFramebuffer():nullptr;
    if(!fb || w!=tft.width() || h<=0 || x0<0 || y0<0 || x0+cols>stride || y0+count>rows ||
       (!direction && (savedRotation!=r || savedHeight!=h))) {
        free(pages); pages=nullptr; return;
    }
    fb+=y0*stride+x0;
    const size_t n=size_t(cols)*count;
    if(direction) {
        free(pages);
        pages=(uint16_t*)heap_caps_malloc(2*n*sizeof(uint16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!pages) return;
        savedRotation=r;
        savedHeight=h;
        sign=(r==1 || r==2)?-direction:direction;
        GuitionCanvasGuard lock(false);
        for(int i=0;i<count;i++) memcpy(pages+i*cols,fb+i*stride,cols*2);
        return;
    }
    if(!pages) return;
    auto *next=pages+n;
    for(int step=0;step<2;step++) {
        {
            GuitionCanvasGuard lock;
            if(step==0) for(int i=0;i<count;i++) memcpy(next+i*cols,fb+i*stride,cols*2);
            const int shift=step==0?(w*45/100)&~1:w-((w/7)&~1);
            for(int i=0;i<count;i++) {
                auto *row=fb+i*stride;
                if(vertical) {
                    int from=i+(sign>0?shift:-shift);
                    auto *source=pages;
                    if(from<0) { from+=count; source=next; }
                    if(from>=count) { from-=count; source=next; }
                    memcpy(row,source+from*cols,cols*2);
                } else {
                    auto *a=pages+cols*i, *b=next+cols*i;
                    if(sign>0) {memcpy(row,a+shift,(w-shift)*2);memcpy(row+w-shift,b,shift*2);}
                    else {memcpy(row,b+w-shift,shift*2);memcpy(row+shift,a,(w-shift)*2);}
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(24));
    }
    {
        GuitionCanvasGuard lock;
        for(int i=0;i<count;i++) memcpy(fb+i*stride,next+i*cols,cols*2);
    }
    free(pages); pages=nullptr;
}
// Only clock and menu loops use this overlay. Never overwrite module screens
// or discard a running task. Existing power-save path remains for those.
extern bool ultraOverlayBusy();
extern void ultraOverlayLift(bool on);
volatile bool ultraRestOff=false;   // the Frequenzfinder works on behind the dimmed face
bool ultraMenuRest() {
    if(ultraRestOff) return false;
    if(!dimmer || isScreenOff || isSleeping) return false;
    const bool testing=Energy::run.active();
    const bool lift=!testing && Raise::enabled && Raise::phase.load()==Raise::Ready;
    if(!testing && !ultraAlwaysOn && !lift) return false;
    inputLock();
    if(!dimmer || isScreenOff || isSleeping) {inputUnlock();return false;}
    int battery=getBattery();
    if(battery>0 && battery<=15) {inputUnlock();return false;}
    ultraResting=true;
    inputUnlock();
    bool sensing=lift && Raise::begin();
    bool bright=false,redraw=true,still=false;
    constexpr uint32_t stillMs=300000;      // 5 min without coarse movement: display dark
    Raise::movedAt=millis();
    bool covered=ultraOverlayBusy();        // B5: UltraOverlay shows the face over a tool, draw nothing here
    int minute=-1,errors=0;
    uint32_t until=0,nextRead=millis(),nextSample=millis();
    uint32_t nextPower=millis();
    while(dimmer && !isSleeping && !isScreenOff) {
        if(ultraStopping() || ringing.load() || SerialCmdPress) {wakeUpScreen();break;}
        uint32_t tick=millis();
        if(testing && int32_t(tick-nextPower)>=0){
            auto &test=Energy::run;
            bool dark=test.middle!=0;
            test.sample(ultraDischargePercent(),tick);
            if(!test.active()) break;
            if(dark!=(test.middle!=0)) redraw=true;
            nextPower=tick+10000UL;
        }
        if(sensing && int32_t(tick-nextSample)>=0) {
            nextSample=tick+85;
            if(Raise::poll()) ++errors; else errors=0;
            if(errors>=3) {
                Raise::rate(false); ultraLiftPower(false); sensing=false; Raise::phase.store(Raise::Fault);
            }
            if(Raise::triggered) {
                Raise::triggered=false;
                if(!bright && sensing) {bright=true;redraw=true;until=tick+5000;Serial.println("[Lift] wake 5s");}
            }
        }
        if(bright && int32_t(tick-until)>=0) {bright=false;redraw=true;}
        const bool quiet=sensing && !bright && millis()-Raise::movedAt>=stillMs;
        if(quiet!=still) {still=quiet;redraw=true;Serial.printf("[Rest] %s\n",still?"dark, no movement for 5 min":"movement, clock again");}
        const bool showTime=(testing ? !Energy::run.middle : ultraAlwaysOn) && !still;
        if(covered!=ultraOverlayBusy()) {covered=!covered;redraw=true;}
        ultraOverlayLift(bright);
        if(!covered && (bright || showTime) && Watch::newsChanged()) redraw=true;   // B4: new message while dimmed
        if(redraw || int32_t(tick-nextRead)>=0) {
            const tm now=ultraLocal(_rtc.getTimeStruct());
            if(redraw || minute!=now.tm_min) {
                battery=getBattery();
                if(battery>0 && battery<=15) break;
                if(covered) {}
                else if(bright || showTime) {Watch::idleDial(now,!bright);Watch::dialLog();}
                else {GuitionCanvasGuard frame;tft.fillScreen(0);}
                Sleep::stay(400);                 // the new picture reaches the panel first
                if(redraw) {
                    inputLock();
                    if(dimmer && !isSleeping && !isScreenOff)
                        setBrightness(bright?int(bruceConfig.bright):showTime?min(8,int(bruceConfig.bright)):0,false);
                    inputUnlock();
                }
                redraw=false;minute=now.tm_min;
            }
            nextRead=millis()+max(1,60-now.tm_sec)*1000UL;
        }
        // L2: awake just long enough for the input task, then sleep until the next sample or minute.
        vTaskDelay(pdMS_TO_TICKS(sensing?15:55));
        if(!bright && !covered) {
            const uint32_t t=millis();
            int32_t left=int32_t(nextRead-t);
            if(sensing) left=min<int32_t>(left,int32_t(nextSample-t));
            Sleep::idle(left);
        }
    }
    if(sensing) {if(!Raise::rate(false)) { ultraLiftPower(false); Raise::phase.store(Raise::Fault); } Serial.printf("[Lift] idle samples %lu\n",(unsigned long)Raise::samples);}
    ultraOverlayLift(false);
    ultraResting=false;
    return true;
}

// ---- eigen Build 13: overlay over a running tool (painted by UltraOverlay) ----
struct UltraOverlayArgs{int mode;bool quiet;const char *name;const char *status;int hold;int sec;};
static void ultraOverlayDrawFn(void *p){
    auto &a=*static_cast<UltraOverlayArgs*>(p);
    // The tool owns the text state of the shared tft object; restore it.
    const uint32_t fg=tft.getTextColor(), bg=tft.getTextBgColor();
    const uint8_t size=tft.getTextSize(), datum=tft.getTextDatum();
    const int16_t cx0=tft.getCursorX(), cy0=tft.getCursorY();
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT,cx=w/2,cy=h/2;
    const bool holding=a.hold>=0 && a.hold<=1000;
    String state=holding?String("Halten: beenden"):String(a.status);
    if(a.mode>=LiveUI::modules){
        Watch::liveMenu(a.name,a.status,a.mode,a.hold);
    } else if(a.mode==1){
        const tm now=ultraLocal(_rtc.getTimeStruct());
        a.sec=now.tm_sec; // painter schedules the next repaint at the full minute
        Watch::dial(now,a.quiet,a.name,state.c_str());
    } else {
        tft.fillRoundRect(cx-165,cy-52,330,104,20,Watch::black);
        tft.drawRoundRect(cx-165,cy-52,330,104,20,Watch::orange);
        tft.setTextDatum(TL_DATUM);
        tft.setTextSize(2);
        tft.setTextColor(Watch::white,Watch::black);
        tft.drawCentreString(String(a.name).substring(0,22),cx,cy-38,1);
        tft.setTextColor(SparkUI::menu().accent,Watch::black);
        tft.drawCentreString(state.substring(0,22),cx,cy-12,1);
    }
    if(holding && a.mode<LiveUI::modules){
        const int y=a.mode==1?cy+170:cy+22, bw=220;
        tft.fillRoundRect(cx-bw/2,y,bw,12,6,Watch::slate);
        tft.fillRoundRect(cx-bw/2,y,max(12,bw*a.hold/1000),12,6,Watch::orange);
    }
    tft.setTextColor(fg,bg);
    tft.setTextSize(size);
    tft.setTextDatum(datum);
    tft.setCursor(cx0,cy0);
}
bool ultraSessionHit(int x,int y){
    // E5: Sitzungsfeld bzw. kleiner Menueknopf laut Zifferblatt-Tabelle (gleich wie die Zeichnung)
    return Watch::sessionHit(x,y);
}
// Returns the second of the minute that was drawn (face), -1 otherwise.
int ultraOverlayPaint(int mode,bool quiet,const char *name,const char *status,int hold){
    UltraOverlayArgs a{mode,quiet,name?name:"",status?status:"",hold,-1};
    canvasOverlayDraw(ultraOverlayDrawFn,&a,mode==2);
    // 13f: log after the display lock, and only when something other than the
    // running seconds changed (it used to print every second).
    Watch::dialLog();
    static int lastMode=-1,lastHold=-2; static bool lastQuiet=false; static char lastName[28]="";
    const int holdKey=hold>=0 && hold<1000?0:hold; // progress steps are not news
    if(hold>1000 || mode!=lastMode || holdKey!=lastHold || quiet!=lastQuiet || strncmp(lastName,a.name,sizeof(lastName)-1)){
        if((mode==1 && !quiet) || hold>1000) Serial.printf("[Overlay] %s | %s | hold %d\n",a.name,a.status,hold);
        lastMode=mode; lastHold=holdKey; lastQuiet=quiet; strlcpy(lastName,a.name,sizeof(lastName));
    }
    return a.sec;
}

// A3 (user 27.12.): hold a module tile, drag it, let go = both modules swap places. The target moves to the
// free place while dragging, so the screen already shows the result. Resting at the left/right edge turns
// the page. Cancel (key, alarm, sleep) or a failed write: old order stays.
extern std::atomic<int> ultraGrab;
extern volatile uint32_t ultraGrabAt;
extern volatile uint32_t ultraTapSeq;
extern volatile int ultraTapX, ultraTapY;
extern volatile int ultraGrabX, ultraGrabY, ultraFingerX, ultraFingerY;
// Logical rectangle -> physical canvas rows (410 pixels each), same mapping as ultraSlide.
struct UltraPatch { int x, y, w, h; };
static UltraPatch ultraPatch(int x, int y, int w, int h) {
    constexpr int stride=TFT_HEIGHT, rows=TFT_WIDTH;
    switch(tft.getRotation()&3){
        case 0: return {stride-y-h, x, h, w};
        case 1: return {stride-x-w, rows-y-h, w, h};
        case 2: return {y, rows-x-w, h, w};
        default: return {x, y, w, h};
    }
}
static bool ultraMoveModule(int &index, bool clean) { // clean: the canvas shows the plain grid
    const int count=options.size(), pages=(count+5)/6, w=tftWidth, h=tft.height();
    int src=-1;
    for(int i=0;i<count;i++) if(options[i].contain(ultraGrabX,ultraGrabY)) src=i;
    if(src<0 || ultraNavHit(ultraGrabX,ultraGrabY)>=0) return false;
    int state=1;
    if(!ultraGrab.compare_exchange_strong(state,2)) return false;
    ultraHapticTick();
    const auto home=UltraUI::tile(w,tftHeight,src%6);
    const String label=options[src].label;
    const char *ic=UltraMenu::iconFor(label.c_str());
    const auto theme=ultraMenuTheme();
    auto *canvas=static_cast<Arduino_Canvas*>(tft.native());
    auto *fb=canvas?canvas->getFramebuffer():nullptr;
    constexpr size_t bytes=size_t(TFT_WIDTH)*TFT_HEIGHT*2;
    void *back=fb?heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT):nullptr; // none: grid is drawn each time
    auto *still=static_cast<uint16_t*>(back);
    constexpr int stride=TFT_HEIGHT;
    auto *tileImage=back?static_cast<uint16_t*>(heap_caps_malloc(size_t(home.w)*home.h*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)):nullptr;
    int page=src/6, target=src, lastX=INT_MIN, lastY=INT_MIN, frames=0, shownX=0, shownY=0, shownTarget=src;
    uint32_t edgeSince=0, worst=0, total=0, wantedSince=0;
    int wanted=src;
    bool base=true, full=true, shown=false;
    auto restore=[&]{
        if(!shown) return;
        const auto r=ultraPatch(shownX,shownY,home.w,home.h);
        for(int i=0;i<r.h;i++) memcpy(fb+(r.y+i)*stride+r.x,still+(r.y+i)*stride+r.x,r.w*2);
        shown=false;
    };
    auto slot=[&](int i){ // one place of the page, redrawn in canvas and background
        if(i<0 || i/6!=page) return;
        const auto t=UltraUI::tile(w,tftHeight,i%6);
        tft.fillRect(t.x,t.y,t.w,t.h,Watch::black);
        if(i!=target){
            const char *si=UltraMenu::iconFor(options[i].label.c_str());
            UltraMenu::card(w>tftHeight,t.x,t.y,t.w,t.h,options[i].label.c_str(),si?si:"star",false,w<tftHeight && (i%2),theme,0xf7df);
        }
        const auto r=ultraPatch(t.x,t.y,t.w,t.h);
        for(int k=0;k<r.h;k++) memcpy(still+(r.y+k)*stride+r.x,fb+(r.y+k)*stride+r.x,r.w*2);
    };
    auto aim=[&](int to){
        if(to==target) return;
        if(target!=src) std::swap(options[src],options[target]);
        target=to;
        if(target!=src) std::swap(options[src],options[target]);
        base=true;
    };
    for(;;){
        state=ultraGrab;
        if(state==4 || ultraStopping() || ringing.load() || isSleeping || isScreenOff){aim(src);break;}
        const int fx=ultraFingerX, fy=ultraFingerY;
        const uint32_t now=millis();
        const int edge=pages<2?0:fx<34?-1:fx>=w-34?1:0;
        if(!edge) edgeSince=0;
        else if(!edgeSince) edgeSince=now;
        else if(state==2 && int32_t(now-edgeSince)>=700){
            aim(src);
            page=(page+pages+edge)%pages;
            edgeSince=now+400; // longer rest before the next page
            base=full=true;
            ultraHapticTick();
        }
        int over=src;
        for(int j=0;j<6;j++){
            const auto t=UltraUI::tile(w,tftHeight,j);
            if(page*6+j<count && fx>=t.x-5 && fx<t.x+t.w+5 && fy>=t.y-5 && fy<t.y+t.h+5) over=page*6+j;
        }
        if(over!=wanted) {wanted=over;wantedSince=now;}
        if(state!=2 || now-wantedSince>=90) aim(over); // passing over a place does not redraw it
        if(state!=2) break; // released
        if(base || fx!=lastX || fy!=lastY){
            GuitionCanvasGuard frame;
            const int x=max(2,min(w-home.w-2,home.x+fx-ultraGrabX));
            const int y=max(2,min(h-home.h-2,home.y+fy-ultraGrabY));
            auto card=[&]{UltraMenu::card(w>tftHeight,x,y,home.w,home.h,label.c_str(),ic?ic:"star",true,w<tftHeight && (src%2),theme,0xf7df);};
            if(!tileImage){ // no PSRAM: whole picture each time
                Watch::grid(page*6,false,nullptr,target);
                card();
            } else {
                restore();
                if(base && full){
                    if(frames || !clean) {Watch::grid(page*6,false,nullptr,target);memcpy(still,fb,bytes);}
                    else {memcpy(still,fb,bytes);slot(src);}
                } else if(base){
                    slot(src);
                    if(shownTarget!=src) slot(shownTarget);
                    if(target!=src && target!=shownTarget) slot(target);
                }
                const auto r=ultraPatch(x,y,home.w,home.h);
                if(!frames){ // drawn once, then moved as a picture; pure black = the corners outside
                    tft.fillRect(x,y,home.w,home.h,Watch::black);
                    card();
                    for(int i=0;i<r.h;i++) memcpy(tileImage+i*r.w,fb+(r.y+i)*stride+r.x,r.w*2);
                    shown=true;shownX=x;shownY=y;
                    restore();
                }
                for(int i=0;i<r.h;i++){
                    auto *to=fb+(r.y+i)*stride+r.x;
                    const auto *from=tileImage+i*r.w;
                    for(int k=0;k<r.w;k++) if(from[k]) to[k]=from[k];
                }
                shown=true;shownX=x;shownY=y;shownTarget=target;
            }
            full=false;
            base=false; lastX=fx; lastY=fy; ++frames;
            const uint32_t took=millis()-now;
            total+=took; worst=max(worst,took);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    free(tileImage);
    free(back);
    bool ok=true;
    if(target!=src){
        Shortcuts::Items order;
        for(auto &o:options) order.push_back(static_cast<MenuItemInterface*>(o.hoverPointer));
        ok=Shortcuts::saveOrder(order);
    }
    const int asked=target;
    if(!ok) aim(src);
    index=target;
    Serial.printf("[Module] %s %d -> %d %s, %d frames, mean %u max %u ms\n",label.c_str(),src,asked,ok?"ok":"not saved",frames,(unsigned)(total/max(1,frames)),(unsigned)worst);
    if(!ok){displayError("Speicherfehler",false);vTaskDelay(pdMS_TO_TICKS(1500));}
    else if(target!=src) ultraHapticTick();
    return true;
}

static void ultraHome(std::vector<MenuItemInterface *> &items, int &index) {
    loadUltraPreferences();
    ultraLoadExtras();
    (void)SparkUI::current();
    static bool face=true;
    int pending=-1;
    auto arrive=[&](){
        face=!ultraReturnMenu();
        pending=ultraAfterStop();
        index=face ? 0 : Watch::origin;
    };
    if(ultraFinishHome()) arrive();
    const bool prevZones=touchZoneOutsideFooterEnabled;
    for(auto *item:Shortcuts::ordered(items))
        options.emplace_back(Shortcuts::label(item->getName()),[item](){item->optionsMenu();},false,nullptr,item);
    if(Energy::armed && !ultraStopping()){
        Energy::armed=false;
        face=true;
        int level=ultraDischargePercent();
        if(level>=40 && !Raise::enabled && !isSleeping && !isScreenOff){
            Energy::run.begin(level,millis());
            inputLock();
            dimmer=true;
            ultraResting=true;
            inputUnlock();
            ultraMenuRest();
            ultraResting=false;
            Energy::finish();
            if(dimmer && !isSleeping)wakeUpScreen();
        }else Energy::status="Start nicht moeglich";
    }
    const int count=options.size(), pages=(count+5)/6;
    if (!count) return;
    if(index<0||index>=count) index=0;
    bool draw=true, highlight=!face;
    int lastMinute=-1, slide=0, lastDrag=0;
    uint32_t nextRead=0, dragTime=0, seenTap=ultraTapSeq; // A4: a tap while a page turns is kept
    menuOptionType=MENU_TYPE_MAIN;
    inputLock();
    touchPoint.Clear();
    NextPagePress = false; PrevPagePress = false;
    ultraPullDown=false; ultraOnFace=face;
    ultraSwipeEnabled=true;
    touchZoneOutsideFooterEnabled=false;
    inputUnlock();
    auto leave=[&](){
        ultraHideMenu();
        inputLock();
        ultraOnFace=false; ultraPullDown=false;
        ultraSwipeEnabled=false;
        touchZoneOutsideFooterEnabled=prevZones;
        touchPoint.Clear();
        inputUnlock();
        tft.setTextDatum(TL_DATUM);
        tft.setTextSize(FP);
        tft.setTextColor(bruceConfig.priColor,bruceConfig.bgColor);
    };
    for(;;){
        if(ultraFinishHome()){
            arrive();draw=true;slide=0;
        }
        if(ultraShowAlarm()) draw=true;
        ultraOnFace=face;
        if(ultraMenuRest()){
            face=true; draw=true; slide=0;
            inputLock();
            touchPoint.Clear();
            NextPagePress = false; PrevPagePress = false; SelPress = false; NextPress = false; PrevPress = false; EscPress = false;
            inputUnlock();
        }
        if (isScreenOff || isSleeping) {vTaskDelay(pdMS_TO_TICKS(25));if(!isSleeping) Sleep::idle(10000);continue;}
        if(face && Watch::newsChanged()) draw=true;
        if (face && (draw || int32_t(millis()-nextRead)>=0)){
            const tm now=ultraLocal(_rtc.getTimeStruct());
            if(draw || now.tm_min!=lastMinute) {Watch::idleDial(now,false);Watch::dialLog();}
            ultraOverlayEnd();
            lastMinute=now.tm_min;
            seenTap=ultraTapSeq;
            nextRead=millis()+max(1,60-now.tm_sec)*1000UL;
            menuOptionLabel="Uhr";
            Raise::start();
            std::vector<Option> dialButtons={{"Menü",[](){}}};
            if(Watch::faceNews) dialButtons.emplace_back("Mesh · "+String(Watch::faceNews)+" neu",[](){});
            ultraPublish(dialButtons,menuOptionLabel,0);
            draw=false;
        } else if(!face && draw){
            menuOptionLabel="Module";
            if(slide) ultraSlide(slide);
            Watch::grid(index,highlight);
            ultraPublish(options,menuOptionLabel,index);
            ultraOverlayEnd();
            if(pending>=0 && pending<count){
                forceMenuOption=pending;
                pending=-1;
            }
            if(slide) ultraSlide(0);
            else seenTap=ultraTapSeq;
            slide=0; draw=false; lastDrag=0;
        }
        const int dx=ultraDragX,dy=ultraDragY;
        const int delta=abs(dx)>abs(dy)?dx:dy;
        const int drag=max(-45,min(45,delta/2));
        // Hochkant liegt hier der zweizeilige Titel. Die Seitengeste bleibt aktiv.
        if(!face && tftWidth>tftHeight && drag!=lastDrag && millis()-dragTime>=30){
            tft.fillRect(tftWidth/2-74,55,148,8,0);
            if(drag) tft.fillRoundRect(tftWidth/2-24+drag,56,48,5,2,SparkUI::menu().accent);
            lastDrag=drag;dragTime=millis();
        }
        if(interpreter_state>0){leave();return;}
        if(!face && ultraGrab.load()==1 && millis()-ultraGrabAt>=600 && ultraMoveModule(index,!highlight && !lastDrag)){
            draw=true;highlight=false;slide=0;continue;
        }
        if(!(ultraPullDown||touchPoint.pressed||(!face && seenTap!=ultraTapSeq)||NextPress||PrevPress||SelPress||EscPress||NextPagePress||PrevPagePress||
             UpPress||DownPress||forceMenuOption>=0)){
            vTaskDelay(pdMS_TO_TICKS(10)); continue;
        }
        inputLock();
        const bool quick=ultraPullDown; ultraPullDown=false;
        const bool live=touchPoint.pressed, tap=live||(!face && seenTap!=ultraTapSeq), back=EscPress, sel=SelPress;
        const int tx=live?touchPoint.x:ultraTapX,ty=live?touchPoint.y:ultraTapY;
        seenTap=ultraTapSeq;
        int pageStep=NextPagePress?1:PrevPagePress?-1:0;
        const int step=(NextPress||DownPress)?1:(PrevPress||UpPress)?-1:0;
        int chosen=forceMenuOption;
        forceMenuOption=-1;
        touchPoint.Clear();
        NextPagePress = false; PrevPagePress = false; NextPress = false; PrevPress = false; SelPress = false; EscPress = false; UpPress = false; DownPress = false;
        AnyKeyPress = false; SerialCmdPress = false;
        inputUnlock();
        previousMillis=millis();
        if(back){face=true;draw=true;continue;}
        if(face && quick){
            leave();
            ultraQuickSettings();
            return;
        }
        if (face) {
            if((chosen==1 && Watch::faceNews) || (tap && Watch::newsHit(tx,ty))){   // B4: Back leads to the face again
                leave();
                canvasHoldFlush(400);
                if(!ultraStopping())returnToMenu=false;
                ultraMeshCore();
                return;
            }
            // Remote option zero is the same button as on the display.
            if(chosen==0 || (tap && Watch::menuHit(tx,ty))){
                face=false; index=0; draw=true; highlight=!tap;
            }
            continue;
        }
        if(chosen<0 && tap){
            const int nav=ultraNavHit(tx,ty);
            if(nav>=0){
                if(nav==0) pageStep=-1;
                else if(nav==2) pageStep=1;
                else {face=true;draw=true;continue;}
            }else for(int j=0;j<count;j++) if(options[j].contain(tx,ty)){chosen=j;break;}
        }
        if(chosen<0 && pageStep && pages>1){
            index=6*((index/6+pages+pageStep)%pages);
            slide=pageStep;draw=true;highlight=false;continue;
        }
        if(chosen<0 && step){
            const int old=index;
            index=(index+count+step)%count;
            if(index/6!=old/6) slide=step;
            draw=true;highlight=true;continue;
        }
        if(chosen<0 && sel) chosen=index;
        if(chosen>=0 && chosen<count){
            face=false;
            index=chosen;
            Watch::rememberModules(chosen);
            auto *target=static_cast<MenuItemInterface*>(options[chosen].hoverPointer);
            leave();
            canvasHoldFlush(400); // 22.12.2026 user: kein Zwischenbild, altes Bild bleibt bis der neue Bildschirm steht
            tft.fillScreen(bruceConfig.bgColor);
            if(target)ultraRunModule(target);
            return;
        }
    }
}
