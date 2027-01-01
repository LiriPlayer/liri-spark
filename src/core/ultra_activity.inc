// Included from ultra_stop.inc. Only active work opts in, never a configuration dialog.
volatile int ultraViewing=0;   // N2, only the loop task changes it
namespace Session {
static SessionView view;
static ActivityTimer countdown;
static uint32_t owner=0;
static int switchTo=-1;
static bool menuAfterStop=false;
static uint64_t nowMs(){return esp_timer_get_time()/1000ULL;}
static bool current(){
    const int t=toolIndex();
    return owner && t>=0 && frames[t].id==owner && !attention && !stopTarget;
}
// Never re-cover a completed timer or switch the screen of the next tool.
static bool showMenu(uint32_t id,int from,int to){
    ensurePainter();
    portENTER_CRITICAL(&mux);
    const bool ok=painter && id==owner && current() && mode==from && hold<0;
    if(ok){mode=to;hintUntil=0;}
    portEXIT_CRITICAL(&mux);
    if(ok) wake();
    return ok;
}
}
void ultraActivityStart(Activity kind,uint32_t ms){
    using namespace Session;
    if(kind==Activity::None) return;
    portENTER_CRITICAL(&mux);
    int t=toolIndex();
    if(t>=0){
        owner=frames[t].id;
        view={}; view.kind=kind; view.page=ultraOrigin()/6;
        if(kind==Activity::Timer) countdown.start(ms,nowMs());
    }
    portEXIT_CRITICAL(&mux);
}
void ultraActivityEnd(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    owner=0;
    view={};
    portEXIT_CRITICAL(&mux);
}
uint32_t ultraCountdown(bool &paused){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    paused=countdown.paused;
    uint32_t left=countdown.left(nowMs());
    portEXIT_CRITICAL(&mux);
    return left;
}
SessionView ultraView(){
    using namespace Session;
    portENTER_CRITICAL(&mux);
    SessionView snapshot=view;
    int t=toolIndex();
    if(t>=0) snapshot.age=(millis()-frames[t].since)/1000;
    portEXIT_CRITICAL(&mux);
    return snapshot;
}
bool ultraAwake(){return ultraView().awake;}
int ultraLayer(){return Session::mode;}
bool ultraReturnMenu(){
    bool requested=Session::menuAfterStop;
    Session::menuAfterStop=false;
    return requested;
}
int ultraAfterStop(){int i=Session::switchTo;Session::switchTo=-1;return i;}

bool ultraBack(){
    using namespace Session;
    if(ultraRinging()){ultraSilence();return true;}
    if(hold>=0 || stopSince.load()) return true;
    const int old=mode;
    portENTER_CRITICAL(&mux);
    bool eligible=current();
    const uint32_t id=owner;
    if(eligible) view.target=-1;
    portEXIT_CRITICAL(&mux);
    if(!eligible){
        if(old==1 && !ultraToolRunning() && ultraInApp()) ultraOverlayOpen(); // its result list waits behind the face
        return old!=0;
    }
    previousMillis=millis();
    const int next=old==LiveUI::modules ? 1 : old==LiveUI::restart ? LiveUI::more : LiveUI::modules;
    showMenu(id,old,next);
    return true;
}
bool ultraMenuGesture(uint32_t id,int layer,int x,int y,int swipe){
    using namespace Session;
    if(!id || mode!=layer || layer<LiveUI::modules || hold>=0 || stopSince.load()) return false;
    const int w=tftWidth,h=tftHeight;
    const int slot=LiveUI::slot(w,h,x,y);
    const int count=ultraModuleCount(), pages=(count+5)/6;
    int dest=layer;
    bool open=false;
    portENTER_CRITICAL(&mux);
    if(id!=owner || !current() || mode!=layer){
        portEXIT_CRITICAL(&mux);
        return false;
    }
    if(swipe){
        if(layer==LiveUI::modules && pages>1) view.page=(view.page+pages+swipe)%pages;
    }else if(slot==1) open=true;
    else if(slot==2) dest=layer==LiveUI::modules?LiveUI::more:LiveUI::modules;
    else if(slot<0 && layer==LiveUI::modules){
        int cw=(w-78)/2,ch=(h-136)/3;
        for(int j=0;j<6;j++){
            int dx=x-34-(j%2)*(cw+10),dy=y-66-(j/2)*(ch+10);
            int i=view.page*6+j;
            if(dx>=0 && dy>=0 && dx<cw && dy<ch && i<count){
                if(i==ultraOrigin()) open=true;
                else {view.target=i;dest=LiveUI::change;}
                break;
            }
        }
    }else if(slot<0){
        auto a=LiveUI::hit(view,layer,w,h,x,y);
        if(a==QuickAction::Awake) view.awake=!view.awake;
        else if(a==QuickAction::Cancel) dest=layer==LiveUI::restart?LiveUI::more:LiveUI::modules;
        else if(a==QuickAction::Restart) dest=LiveUI::restart;
        else if(view.kind==Activity::Timer && a!=QuickAction::None){
            countdown.apply(a,nowMs());
            view.paused=countdown.paused;
            dest=LiveUI::more;
        }
    }
    if(dest!=LiveUI::change) view.target=-1;
    portEXIT_CRITICAL(&mux);
    if(id!=ultraToolInstance() || attention || stopTarget || mode!=layer) return false;
    hintUntil=0;
    if(open) ultraOverlayOpen();
    else return showMenu(id,layer,dest);
    return true;
}
