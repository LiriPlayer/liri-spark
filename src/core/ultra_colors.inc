// A manual edit overrides only the selected field of the active theme.
extern bool ultraMenuRest();
extern void ultraText(const String &,int,int,int,uint16_t,uint16_t);
namespace Watch {
static void label(const char *,int,int,uint16_t,uint16_t,bool,uint16_t,int);
}
namespace DialColors {
// E4: five dial fields + the menu accent (Plan §7.1 color[6]); swatches live in ultra_theme.h.
enum Field { Digits, Background, DateInk, Charge, Colon, Fields, MenuAccent=Fields, AllFields };
static const char *const titles[]={"Ziffern","Hintergrund","Datum","Akku","Doppelpunkt","Menü-Akzent"};
static constexpr const SparkUI::Swatch *palette=SparkUI::swatches;
using SparkUI::Scheme;
static_assert(Fields == sizeof(Scheme{}.id));
struct Draft {
    Scheme dial;
    uint8_t menu=SparkUI::Auto;
    uint8_t &id(int f){return f==MenuAccent?menu:dial.id[f];}
    uint16_t get(int f) const{
        if(f!=MenuAccent)return dial.get(f);
        return menu<SparkUI::Auto?palette[menu].rgb:SparkUI::dial().accent;
    }
};
} // namespace DialColors

uint16_t SparkUI::Scheme::get(int field) const {
    using namespace DialColors;
    if(id[field]<SparkUI::Auto)return SparkUI::swatches[id[field]].rgb;
    const auto &p=SparkUI::dial();
    switch(field) {
        case Digits: return p.text;
        case Charge: return p.secondary;
        case Background: return 0;
        default: return p.accent;
    }
}

namespace DialColors {
static bool commit(const Draft &d, bool solid=false){
    auto s=SparkUI::current();
    s.dial=d.dial;
    s.menuColor=d.menu;
    if(solid)s.back[0]=0;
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
static void drawPicker(std::vector<Option> &rows,Draft &draft,int field){
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT;
    const int cx=w/2,chosen=draft.id(field),dx=(w-60)/4,dy=(h-227)/4;
    const auto now=ultraLocal(_rtc.getTimeStruct());
    char time[10],date[12],level[12];
    snprintf(time,sizeof time,"%02d:%02d",bruceConfig.clock24hr?now.tm_hour:(now.tm_hour+11)%12+1,now.tm_min);
    snprintf(date,sizeof date,"%02d.%02d.",now.tm_mday,now.tm_mon+1);
    snprintf(level,sizeof level,"%d %%",getBattery());
    GuitionCanvasGuard frame;
    tft.fillScreen(0);
    tft.setTextDatum(TL_DATUM);
    const auto &p=SparkUI::menu();
    auto &reset=rows[18];
    reset.x=w-204; reset.y=15; reset.w=132; reset.h=44;
    const auto &f=UltraType::font(UltraFaceData::MF_PARENT_H);
    UltraMenu::plot()=[](int x,int y,uint16_t color){auto *cv=tft.native();if(cv)cv->drawPixel(x,y,color);};
    const int left=76, room=reset.x-left-6;
    UltraMenu::text(f,titles[field],left,32,0,p.text,0,room);
    UltraMenu::text(f,chosen==SparkUI::Auto?"Automatisch":palette[chosen].name,left,54,0,p.secondary,0,room);
    tft.fillRoundRect(reset.x,reset.y,reset.w,reset.h,18,p.active);
    UltraMenu::textCentre(f,reset.label.c_str(),reset.x+66,UltraMenu::baseFor(f,37),0,p.text,p.active,126);
    const uint16_t bg=draft.get(Background);
    tft.fillRoundRect(30,64,w-60,75,18,bg);
    Watch::label(time,cx-57,127,draft.get(Digits),bg,true,draft.get(Colon),2);
    Watch::label(date,cx+101,97,draft.get(DateInk),bg,false,0,1);
    Watch::label(level,cx+101,131,draft.get(Charge),bg,false,0,1);
    if(field==MenuAccent)tft.fillRoundRect(cx-60,67,120,8,4,draft.get(MenuAccent));
    for(int i=0;i<16;i++){
        auto &b=rows[i];
        b.x=34+(i%4)*dx;b.y=147+(i/4)*dy;b.w=dx-8;b.h=dy-7;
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
        const uint16_t fill=i?draft.get(MenuAccent):SparkUI::menu().surface;
        tft.fillRoundRect(b.x,b.y,b.w,b.h,18,fill);
        ultraText(b.label,b.x+b.w/2,b.y+24,b.w-8,i?contrast(fill):0xffff,fill);
    }
    tft.setTextSize(FP);
}
static void pick(int field){
    Draft draft{SparkUI::current().dial,SparkUI::current().menuColor};
    bool picked=false;
    std::vector<Option> rows;
    rows.reserve(19);
    for(auto &p:SparkUI::swatches)rows.emplace_back(p.name,[](){});
    rows.emplace_back("Abbrechen",[](){});
    rows.emplace_back("Speichern",[](){});
    rows.emplace_back("Themenfarbe",[](){});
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
            ultraPublish(rows,titles[field],draft.id(field)==SparkUI::Auto?18:draft.id(field));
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
            for(int i=0;i<19;i++)if(rows[i].contain(touchPoint.x,touchPoint.y))action=i;
        }
        touchPoint.Clear();
        EscPress=false;NextPagePress=false;PrevPagePress=false;
        NextPress=false;PrevPress=false;UpPress=false;DownPress=false;SelPress=false;
        AnyKeyPress=false;SerialCmdPress=false;
        inputUnlock();
        previousMillis=millis();
        if(cancel || action==16 || ultraStopping())break;
        if(action==18){draft.id(field)=SparkUI::Auto;picked=true;redraw=true;}
        if(action==17){if(!picked || commit(draft,field==Background && draft.id(field)!=SparkUI::Auto))break;redraw=true;}
        if(action>=0 && action<16){draft.id(field)=action;picked=true;redraw=true;}
    }
    ultraHideMenu();
    inputLock();
    ultraSwipeEnabled=false;
    touchZoneOutsideFooterEnabled=zones;
    touchPoint.Clear();
    inputUnlock();
}
static void reset(){
    std::vector<Option> confirm={{"Abbrechen",[](){}},{"Standard",[](){commit(Draft{});}}};
    loopOptions(confirm,MENU_TYPE_SUBMENU,"Farben zurücksetzen?");
}
} // namespace DialColors
// E4 · Design › Farben: 6 fields, each with preview, Abbrechen/Speichern; Standard = theme colours.
void ultraColours(){
    using namespace DialColors;
    int index=0;
    while(!returnToMenu && !ultraStopping()){
        std::vector<Option> rows;
        const Draft now{SparkUI::current().dial,SparkUI::current().menuColor};
        for(int i=0;i<AllFields;i++){
            rows.emplace_back(titles[i],[i](){pick(i);});
            rows.back().hasColor=true;
            rows.back().color=now.get(i);
        }
        rows.emplace_back("Standard",DialColors::reset);
        index=loopOptions(rows,MENU_TYPE_SUBMENU,"Farben",index);
        if(index<0)break;
    }
}
// E4 · Design › Themen: 8 themes. A change resets own pictures/colours: list them first,
// «Abbrechen» is the default. Style and manual DIM motif stay. Both pictures are checked
// before anything is stored (SparkUI::apply), so no half design becomes active.
static void ultraThemeApply(int id){
    const auto &s=SparkUI::current();
    std::vector<String> lost;
    if(SparkUI::ownPicture(s.start) || !s.start[0])lost.push_back(s.start[0]?"Eigenes Startbild":"Startbild Liri");
    if(SparkUI::ownPicture(s.back) || !s.back[0])lost.push_back(s.back[0]?"Eigener Hintergrund":"Hintergrund Farbe");
    if(SparkUI::ownColours(s))lost.push_back("Eigene Farben");
    if(!lost.empty()){
        std::vector<Option> c={{"Abbrechen",[](){}},{"Übernehmen",[](){}}};
        for(auto &l:lost){c.emplace_back(l,[](){});c.back().enabled=false;}
        if(loopOptions(c,MENU_TYPE_SUBMENU,"Wird zurückgesetzt",0)!=1)return;
    }
    if(SparkUI::apply(id))displayInfo(String(SparkUI::themes[id].name)+" übernommen",true);
}
void ultraThemes(){
    const int active=SparkUI::current().theme;
    std::vector<Option> rows;
    for(int i=1;i<SparkUI::Count;++i){
        const auto &p=SparkUI::themes[i];
        rows.emplace_back(p.name,[i](){ultraThemeApply(i);},i==active);
        rows.back().hasColor=true;
        rows.back().color=p.accent;
    }
    loopOptions(rows,MENU_TYPE_SUBMENU,"Themen",active>0?active-1:0);
}
