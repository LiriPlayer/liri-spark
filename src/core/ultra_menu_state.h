#pragma once
#include <globals.h>
void ultraPublish(const std::vector<Option>&,const String&,int);
void ultraHideMenu();
inline int ultraDepth=0;
// Tall +/- footer during timer setup and brightness adjustment.
inline volatile bool ultraStepKeys=false;
inline bool ultraChildBack=false;
bool ultraStopping();
class MenuItemInterface;
void ultraRunModule(MenuItemInterface *m);   // ultra_shortcuts.inc
// N9 · Back rule after a tool. About 70 Bruce tools set returnToMenu when they end, which threw the user out to
// the module tiles. A real "home"/"stop" on the watch always has ultraStopping(); everything else only means
// "tool finished": ultraUnwind() clears it and the list the tool came from is shown again.
inline bool ultraLeaveModule=false;   // explicit wish: row "Main Menu", battery test
inline bool ultraItemRan=false;       // the module list ended because one of its entries ran
inline int ultraBaseDepth=1;
inline String ultraModuleName;       // module on screen, "" = tiles or watch face
inline String ultraReturnTo;         // M6: a script needs all menus closed; reopen this module when it ends
inline bool ultraUnwind(){
    if(ultraStopping() || ultraLeaveModule || interpreter_state>0) return true;
    returnToMenu=false;
    return false;
}
bool ultraShowAlarm();
void ultraRequestHome();
void ultraToggleHome();
bool ultraToolAttentionActive();
// eigen Build 13: sessions behind the watch face (ultra_stop.inc)
void ultraFramePush(bool tool,const char *name);
void ultraFramePop();
String ultraMenuOwner(); // label of the entry whose tool is open, "" = none
void ultraFrameKeep();
uint32_t ultraToolInstance();
bool ultraToolRunning();
void ultraToolStatus(const char *s);
void ultraToolNews(const char *s); // FF17: like ultraToolStatus, the dimmed face shows it within ~1.5 s
void ultraToolAttention();
bool ultraOverlayActive();
bool ultraOverlayBusy();
void ultraOverlayOpen();
void ultraOverlayEnd();
void ultraHoldProgress(int permille);
bool ultraRequestStop(uint32_t instance);
void ultraSessionInfo();
// eigen 13f: USB serial guard (ultra_stop.inc) and the 1 min dim time in apps
void ultraSerialGuardStart();
void ultraSerialTest(int seconds);
void ultraSerialReport();
void ultraSerialGuard(bool on);
bool ultraInApp();
void ultraStopHint();
// USB "nav hangtest" (test only): the timer loop stops seeing Esc, like a hung tool.
inline volatile bool ultraHangTest=false;
struct UltraFrameScope{
    UltraFrameScope(bool tool,const char *name){ultraFramePush(tool,name);}
    ~UltraFrameScope(){ultraFramePop();}
};
struct UltraSnapshot{
    String title;
    std::vector<String> labels;
    int active=-1;
    int type=0;
};
UltraSnapshot ultraSnapshot();
bool ultraChoose(int index,String &name);
