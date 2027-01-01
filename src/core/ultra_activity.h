#pragma once
#include <stdint.h>

enum class Activity : uint8_t { None, Timer, Tracker, Liri, Spectrum, Recording, Chat };
enum class QuickAction : uint8_t { None, Pause, Plus, Restart, Awake, Back, Confirm, Cancel };
struct SessionView {
    Activity kind=Activity::None;
    bool paused=false, awake=false;
    int page=0, target=-1;
    uint32_t age=0;
};
namespace LiveUI {
constexpr int modules=3, more=4, change=5, restart=6;
inline int edge(int w){ return 34+87; }
inline int slot(int w,int h,int x,int y){
    if(y<h-48) return -1;
    return x<edge(w)?0:x>=w-edge(w)?2:1;
}
inline int rowHeight(int h){return (h-164)/4;}
inline int top(int h,int i){return 108+i*rowHeight(h);}
inline QuickAction button(const SessionView &v,int mode,int i){
    if(mode==restart) return i==1 ? QuickAction::Confirm : i==2 ? QuickAction::Cancel : QuickAction::None;
    if(mode==change) return i==2 ? QuickAction::Cancel : QuickAction::None;
    if(mode!=more) return QuickAction::None;
    if(i==3) return QuickAction::Awake;
    if(v.kind!=Activity::Timer) return QuickAction::None;
    return i==0 ? QuickAction::Pause : i==1 ? QuickAction::Plus : i==2 ? QuickAction::Restart : QuickAction::None;
}
inline QuickAction hit(const SessionView &v,int mode,int w,int h,int x,int y){
    if(x<36 || x>=w-36) return QuickAction::None;
    for(int i=0;i<4;i++)
        if(y>=top(h,i) && y<top(h,i)+rowHeight(h)-8) return button(v,mode,i);
    return QuickAction::None;
}
}
// Called only with the session lock held. Use a monotonic clock even during long pauses.
struct ActivityTimer {
    uint32_t initial=0, frozen=0;
    uint64_t deadline=0;
    bool paused=false;
    void start(uint32_t ms,uint64_t now){initial=ms;frozen=0;deadline=now+ms;paused=false;}
    uint32_t left(uint64_t now) const {return paused?frozen:now>=deadline?0:uint32_t(deadline-now);}
    bool apply(QuickAction a,uint64_t now){
        const uint32_t remaining=left(now);
        if(!remaining) return false;
        if(a==QuickAction::Pause){
            if(paused) deadline=now+frozen; else frozen=remaining;
            paused=!paused;
        }else if(a==QuickAction::Plus){
            if(remaining>359999000UL-60000UL) return false;
            if(paused) frozen+=60000UL; else deadline+=60000UL;
        }else if(a==QuickAction::Confirm) start(initial,now);
        else return false;
        return true;
    }
};
// 27.12.2026 N2: an open signal (recording, level curve, meter) counts as use: the screen dims after 5 min
// without a touch instead of 1 min. Dimmer "off" stays off.
extern volatile int ultraViewing;
struct UltraViewing {
    UltraViewing(){ultraViewing=ultraViewing+1;}
    ~UltraViewing(){ultraViewing=ultraViewing-1;}
    UltraViewing(const UltraViewing&)=delete;
    UltraViewing& operator=(const UltraViewing&)=delete;
};
void ultraActivityStart(Activity kind,uint32_t ms=0);
void ultraActivityEnd();
struct RunningActivity {
    explicit RunningActivity(Activity kind,uint32_t ms=0){ultraActivityStart(kind,ms);}
    ~RunningActivity(){ultraActivityEnd();}
    RunningActivity(const RunningActivity&)=delete;
    RunningActivity& operator=(const RunningActivity&)=delete;
};
uint32_t ultraCountdown(bool &paused);
bool ultraAwake();
bool ultraBack();
int ultraLayer();
bool ultraMenuGesture(uint32_t id,int layer,int x,int y,int swipe);
SessionView ultraView();
int ultraModuleCount();
int ultraOrigin();
int ultraAfterStop();
bool ultraReturnMenu();

