// A manual edit overrides only the selected field of the active theme.
extern bool ultraMenuRest();
extern void ultraText(const String &,int,int,int,uint16_t,uint16_t);
namespace Watch {
static void label(const char *,int,int,uint16_t,uint16_t,bool,uint16_t,int);
}
namespace DialColors {
enum Field { Digits, Background, DateInk, Charge, Colon, Fields };
static const char *const titles[]={"Ziffern","Hintergrund","Datum","Akku","Doppelpunkt"};
struct Swatch {const char *name;uint16_t rgb;};
static constexpr Swatch palette[]={
    {"Schwarz",0x0000},{"Graphit",0x3186},{"Silber",0xb67b},{"Weiss",0xffff},
    {"Nachtblau",0x10e5},{"Blau",0x229f},{"Himmel",0x8ddf},{"Türkis",0x07ff},
    {"Petrol",0x1145},{"Grün",0x3668},{"Mint",0x7739},{"Limette",0xbfe5},
    {"Violett",0xb49f},{"Pink",0xfb78},{"Rot",0xf965},{"Orange",0xfcaa}
};
static_assert(sizeof(palette)/sizeof(*palette)==16);
using SparkUI::Scheme;
static_assert(Fields == sizeof(Scheme{}.id));
} // namespace DialColors

uint16_t SparkUI::Scheme::get(int field) const {
    using namespace DialColors;
    if(id[field]!=SparkUI::Auto)return DialColors::palette[id[field]].rgb;
    const auto &p=SparkUI::dial();
    switch(field) {
        case Digits: return p.text;
        case Charge: return p.secondary;
        case Background: return 0;
        default: return p.accent;
    }
}

namespace DialColors {
static bool commit(const Scheme &colors, bool solid=false){
    auto s=SparkUI::current();
    s.dial=colors;
    if(solid)s.face[0]=0;
    return SparkUI::save(s);
}
static constexpr uint16_t blend(uint16_t ink,uint16_t bg,int a){
    const int b=7-a;
    return ((((ink>>11)*a+(bg>>11)*b)/7)<<11) |
           (((((ink>>5)&63)*a+((bg>>5)&63)*b)/7)<<5) |
           (((ink&31)*a+(bg&31)*b)/7);
}
static constexpr int brightness(uint16_t c){
    return ((c>>11)*60+((c>>5)&63)*59+(c&31)*22)/25;
}
static constexpr uint16_t contrast(uint16_t ink){return brightness(ink)<125?0xffff:0;}
static constexpr uint16_t legibleBase(uint16_t ink,uint16_t bg){
    const int d=brightness(ink)-brightness(bg);
    return (d<88 && d>-88)?contrast(ink):bg;
}
static void drawPicker(std::vector<Option> &rows,const Scheme &draft,int field){
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT;
    const int cx=w/2,chosen=draft.id[field],dx=(w-60)/4,dy=(h-212)/4;
    const auto now=ultraLocal(_rtc.getTimeStruct());
    char time[10],date[12],level[12];
    snprintf(time,sizeof time,"%02d:%02d",bruceConfig.clock24hr?now.tm_hour:(now.tm_hour+11)%12+1,now.tm_min);
    snprintf(date,sizeof date,"%02d.%02d.",now.tm_mday,now.tm_mon+1);
    snprintf(level,sizeof level,"%d %%",getBattery());
    GuitionCanvasGuard frame;
    tft.fillScreen(0);
    tft.setTextDatum(TL_DATUM);
    ultraText(String(titles[field])+"  "+(chosen==SparkUI::Auto?"Motiv":palette[chosen].name),cx,28,w-122,0xffff,0);
    const uint16_t bg=draft.get(Background);
    tft.fillRoundRect(30,49,w-60,75,18,bg);
    Watch::label(time,cx-57,112,draft.get(Digits),bg,true,draft.get(Colon),2);
    Watch::label(date,cx+101,82,draft.get(DateInk),bg,false,0,1);
    Watch::label(level,cx+101,116,draft.get(Charge),bg,false,0,1);
    for(int i=0;i<16;i++){
        auto &b=rows[i];
        b.x=34+(i%4)*dx;b.y=132+(i/4)*dy;b.w=dx-8;b.h=dy-7;
        const uint16_t ink=palette[i].rgb;
        tft.fillRoundRect(b.x,b.y,b.w,b.h,12,ink);
        tft.drawRoundRect(b.x,b.y,b.w,b.h,12,0x8410);
        if(i==chosen){
            const int x=b.x+b.w/2,y=b.y+b.h/2;
            for(int k=-1;k<=2;k++){
                tft.drawLine(x-10,y+k,x-3,y+7+k,contrast(ink));
                tft.drawLine(x-3,y+7+k,x+11,y-8+k,contrast(ink));
            }
        }
    }
    for(int i=0;i<2;i++){
        auto &b=rows[16+i];
        b.x=i?cx+6:64;b.y=h-76;b.w=cx-70;b.h=49;
        const uint16_t fill=i?SparkUI::menu().accent:SparkUI::menu().surface;
        tft.fillRoundRect(b.x,b.y,b.w,b.h,18,fill);
        ultraText(b.label,b.x+b.w/2,b.y+24,b.w-8,i?0:0xffff,fill);
    }
    tft.setTextSize(FP);
}
static void pick(int field){
    Scheme draft=SparkUI::current().dial;
    bool picked=false;
    std::vector<Option> rows;
    rows.reserve(18);
    for(auto &p:palette)rows.emplace_back(p.name,[](){});
    rows.emplace_back("Abbrechen",[](){});
    rows.emplace_back("Speichern",[](){});
    const bool zones=touchZoneOutsideFooterEnabled;
    inputLock();
    touchZoneOutsideFooterEnabled=false;
    touchPoint.Clear();
    ultraSwipeEnabled=true;
    inputUnlock();
    bool redraw=true;
    while(!returnToMenu && !ultraStopping()){
        if(ultraShowAlarm() || ultraMenuRest())redraw=true;
        if(isSleeping || isScreenOff){redraw=true;delay(25);continue;}
        if(redraw){
            drawPicker(rows,draft,field);
            ultraPublish(rows,titles[field],draft.id[field]==SparkUI::Auto?17:draft.id[field]);
            redraw=false;
        }
        if(!(touchPoint.pressed || EscPress || NextPagePress || PrevPagePress ||
             NextPress || PrevPress || SelPress || UpPress || DownPress || forceMenuOption>=0)){
            delay(10);continue;
        }
        inputLock();
        int action=forceMenuOption;
        forceMenuOption=-1;
        const bool cancel=EscPress;
        if(touchPoint.pressed && !NextPagePress && !PrevPagePress){
            for(int i=0;i<18;i++)if(rows[i].contain(touchPoint.x,touchPoint.y))action=i;
        }
        touchPoint.Clear();
        EscPress=false;NextPagePress=false;PrevPagePress=false;
        NextPress=false;PrevPress=false;UpPress=false;DownPress=false;SelPress=false;
        AnyKeyPress=false;SerialCmdPress=false;
        inputUnlock();
        previousMillis=millis();
        if(cancel || action==16 || ultraStopping())break;
        if(action==17){if(!picked || commit(draft,field==Background))break;redraw=true;}
        if(action>=0 && action<16){draft.id[field]=action;picked=true;redraw=true;}
    }
    ultraHideMenu();
    inputLock();
    ultraSwipeEnabled=false;
    touchZoneOutsideFooterEnabled=zones;
    touchPoint.Clear();
    inputUnlock();
}
static void reset(){
    std::vector<Option> confirm={{"Abbrechen",[](){}},{"Standard",[](){commit(SparkUI::defaults(SparkUI::current().theme));}}};
    loopOptions(confirm,MENU_TYPE_SUBMENU,"Farben zurücksetzen?");
}
} // namespace DialColors
static void dialColorMenu(){
    using namespace DialColors;
    int index=0;
    while(!returnToMenu && !ultraStopping()){
        std::vector<Option> rows;
        for(int i=0;i<Fields;i++){
            rows.emplace_back(titles[i],[i](){pick(i);});
            rows.back().hasColor=true;
            rows.back().color=SparkUI::current().dial.get(i);
        }
        rows.emplace_back("Standard",DialColors::reset);
        index=loopOptions(rows,MENU_TYPE_SUBMENU,"Farben",index);
        if(index<0)break;
    }
}

static void menuColorMenu(){
    const auto active=SparkUI::current().menu;
    std::vector<Option> rows;
    for(int i=0;i<SparkUI::Count;++i){
        const auto &p=SparkUI::themes[i];
        rows.emplace_back(p.name,[i](){
            auto s=SparkUI::current();
            s.menu=i;
            SparkUI::save(s);
        },i==active);
        rows.back().hasColor=true;
        rows.back().color=p.accent;
    }
    loopOptions(rows,MENU_TYPE_SUBMENU,"Menüfarbe",active);
}
void ultraThemes(){
    const int active=SparkUI::current().theme;
    std::vector<Option> rows;
    for(int i=1;i<SparkUI::Count;++i){
        const auto &p=SparkUI::themes[i];
        rows.emplace_back(p.name,[i](){
            // Re-selecting the current design also clears its manual overrides.
            if(SparkUI::apply(i))displayInfo(String(SparkUI::themes[i].name)+" übernommen",true);
        },i==active);
        rows.back().hasColor=true;
        rows.back().color=p.accent;
    }
    rows.emplace_back("Farben",dialColorMenu);
    rows.emplace_back("Menüfarbe",menuColorMenu);
    loopOptions(rows,MENU_TYPE_SUBMENU,"Themen",active?active-1:0);
}
