// Included after D+ so keyboard and messenger share the PSRAM canvas and theme.
#include "ultra_kb_touch.h"
namespace UltraDp {
static int nextChar(const String &s, int i) {
    do ++i; while (i < int(s.length()) && (uint8_t(s[i]) & 192) == 128);
    return i;
}
static int prevChar(const String &s, int i) {
    while (i > 0 && (uint8_t(s[--i]) & 192) == 128) {}
    return i;
}
#include "ultra_key_glyphs.inc"
struct SparkKeys {
    UltraKb::Key bounds[48];
    String label[48];
    enum { Cancel, Done, Erase, Lower, Page, Space, Left, Right, Letter };
    uint8_t action[48];
    int count = 0, page = 0, kind, limit, cursor;
    bool caps = false, mask;
    String value, title;
    SparkKeys(String s, int n, String t, bool hidden, int mode)
        : kind(mode), limit(n), cursor(s.length()), mask(hidden), value(s), title(t) {}
    void add(int x,int y,int w,int h,String text,int cmd) {
        if (count >= 48) return;
        bounds[count] = {int16_t(x+2),int16_t(y+2),int16_t(w-4),int16_t(h-4)};
        label[count] = text;
        action[count++] = cmd;
    }
    void layout() {
        count = 0;
        const int top = wide()?102:136, pitch = (sh()-top-12)/5;
        const bool fr = bruceConfig.keyboardLang=="AZERTY", de = bruceConfig.keyboardLang=="QWERTZ";
        const char *rows[] = {fr?"azertyuiop":de?"qwertzuiop":"qwertyuiop",
                              fr?"qsdfghjklm":"asdfghjkl",fr?"wxcvbn":de?"yxcvbnm":"zxcvbnm","äöüß,.?!"};
        const char *symbols[] = {"1234567890","@#%&*-_+=","()/\\[]{}","!?:;.,'\"$"};
        const char *extra[] = {"<>|~^§°\x60","éèàçù£µ¨","@#%&+-*/","=_:;.,?!"};
        const char *hex[] = {"0123","4567","89AB","CDEF"};
        const char *num[] = {"123","456","789",".0"};
        for(int r=0;r<4;++r) {
            String s = kind==1?hex[r]:kind==2?num[r]:page==1?symbols[r]:page==2?extra[r]:rows[r];
            if(caps && !page) {
                if(kind==1) s.toLowerCase();
                else { s.toUpperCase(); s.replace("ä","Ä"); s.replace("ö","Ö"); s.replace("ü","Ü"); }
            }
            int n=0;
            for(int i=0;i<int(s.length());i=nextChar(s,i)) ++n;
            const int offset = r==3 ? 47:3, width=sw()-2*offset, y=top+r*pitch;
            if(r==3) add(3,y,44,pitch,"<",Left);
            for(int j=0,i=0;j<n;++j) {
                const int end=nextChar(s,i);
                add(offset+width*j/n,y,width*(j+1)/n-width*j/n,pitch,s.substring(i,end),Letter);
                i=end;
            }
            if(r==3) add(sw()-47,y,44,pitch,">",Right);
        }
        int x=wide()?48:40, y=top+4*pitch;
        int span=sw()-2*x;
        if(!kind) {
            add(x,y,67,pitch,page==0?"123":page==1?"#+=":"ABC",Page); x+=67; span-=67;
        }
        if(kind!=2) {
            add(x,y,60,pitch,page?"ABC":caps?"abc":"ABC",page?Page:Lower);
            x+=60; span-=60;
        }
        add(x,y,span-90,pitch,"Leer",Space);
        add(x+span-90,y,90,pitch,"Löschen",Erase);
        add(55,11,92,48,"Abbruch",Cancel);
        add(sw()-147,11,92,48,title=="Nachricht"?"Senden":"Fertig",Done);
    }
    void draw(int lit,int old,bool full) {
        if(full) clear();
        else for(int y=wide()?58:72;y<(wide()?101:120);++y)
            memset(UltraOv::s.px+y*sw(),0,sw()*2);
        const int w=sw(), cy=wide()?78:95;
        centred(title,w/2,30,F_SMALL,pal().secondary,w-300);
        box({20,cy-19,w-40,38},kDisabled,13);
        String left,right;
        const int room=w-146;
        for(int i=cursor;i<int(value.length());) {
            int e=nextChar(value,i);
            String s=right+(mask?String("*"):value.substring(i,e));
            if(UltraOv::textW(s.c_str(),F_ROW)>room/3) break;
            right=s; i=e;
        }
        for(int i=cursor;i>0;) {
            int a=prevChar(value,i);
            String s=(mask?String("*"):value.substring(a,i))+left;
            if(UltraOv::textW(s.c_str(),F_ROW)+UltraOv::textW(right.c_str(),F_ROW)>room) break;
            left=s; i=a;
        }
        int cx=34+UltraOv::textW(left.c_str(),F_ROW);
        sparkText(left,32,cy,F_ROW,kWhite);
        box({cx,cy-12,2,24},pal().accent,1);
        sparkText(right,cx+5,cy,F_ROW,kWhite);
        centred(String(value.length())+"/"+String(limit),w-68,cy,F_SMALL,int(value.length())>=limit?kDanger:kMuted,84);
        for(int i=0;i<count;++i) {
            if(!full && i!=old && i!=lit) continue;
            auto b=bounds[i];
            const bool bright=i==lit || action[i]==Done;
            box({b.x,b.y,b.w,b.h},i==lit?pal().secondary:bright?pal().accent:action[i]==Letter?kDisabled:pal().active,12);
            const int mid=b.x+b.w/2, y=b.y+b.h/2;
            if(action[i]==Letter) sparkText(label[i],mid-UltraOv::textW(label[i].c_str(),F_TITLE)/2,y,F_TITLE,bright?kDark:kWhite);
            else centred(label[i],mid,y,action[i]==Erase || action[i]==Cancel || action[i]==Space?F_SUB:F_FOOT,
                         bright?kDark:action[i]==Cancel?kDanger:pal().text,b.w-4);
        }
        UltraOv::show();
    }
    void edit(int i) {
        switch(action[i]) {
            case Erase: if(cursor) {int a=prevChar(value,cursor); value.remove(a,cursor-a); cursor=a;} break;
            case Left: cursor=prevChar(value,cursor); break;
            case Right: if(cursor<int(value.length())) cursor=nextChar(value,cursor); break;
            case Page: page=label[i]=="ABC"?0:(page+1)%3; layout(); break;
            case Lower: caps=!caps; layout(); break;
            default: {
                String c=action[i]==Space?String(" "):label[i];
                if(int(value.length()+c.length())<=limit) {
                    String updated=value.substring(0,cursor)+c+value.substring(cursor);
                    if(updated.length()==value.length()+c.length()) {value=updated;cursor+=c.length();}
                }
            }
        }
    }
    String run() {
        if(!open()) return "\x1B";
        RawScope raw;
        layout();
        UltraKb::Touch touch(bounds,count);
        int shown=-2, focus=-1;
        bool dirty=true, repeated=false, publish=true;
        uint32_t due=0;
        while(!ultraStopping()) {
            if(ultraShowAlarm() || ultraMenuRest()) {dirty=publish=true; if(!open()) break;}
            int lit=touch.lit()>=0?touch.lit():focus;
            if(!asleep() && (dirty || shown!=lit)) {
                draw(lit,shown,publish); shown=lit; dirty=false;
                if(publish) {
                    std::vector<Option> opts;
                    for(int i=0;i<count;++i) opts.push_back({label[i],[](){}});
                    ultraPublish(opts,title.c_str(),0); publish=false;
                }
            }
            inputLock();
            int i=forceMenuOption;
            bool esc=EscPress;
            if(NextPress || PrevPress) focus=(focus+count+(NextPress?1:-1))%count;
            if(SelPress && focus>=0) i=focus;
            NextPress=false; PrevPress=false; SelPress=false; EscPress=false;
            forceMenuOption=-1;
            inputUnlock();
            if(esc) break;
            UltraRawEvent e;
            if(i<0 && ultraRawPop(e)) {
                focus=-1;
                int old=touch.lit();
                i=touch.feed(e.n,e.x,e.y);
                if(repeated && i>=0 && action[i]==Erase) i=-1;
                if(old!=touch.lit()) {repeated=false; due=millis()+480;}
            } else if(i<0 && touch.lit()>=0 && action[touch.lit()]==Erase && int32_t(millis()-due)>=0) {
                i=touch.lit(); repeated=true; due=millis()+100;
            } else if(i<0) {delay(5); continue;}
            if(i<0 || i>=count) continue;
            if(!repeated) ultraHapticTick();
            if(action[i]==Cancel) break;
            if(action[i]==Done) return value;
            if(action[i]==Page || action[i]==Lower) {publish=true; focus=-1;}
            edit(i);
            if(publish) touch=UltraKb::Touch(bounds,count);
            dirty=true;
        }
        return "\x1B";
    }
};
}
String ultraSparkKeyboard(String s,int limit,String title,bool mask,int kind) {
    auto *kb=new(std::nothrow) UltraDp::SparkKeys(s,limit,title,mask,kind);
    if(!kb) return "\x1B";
    String result=kb->run();
    delete kb;
    ultraHideMenu();
    UltraOv::end();
    return result;
}
