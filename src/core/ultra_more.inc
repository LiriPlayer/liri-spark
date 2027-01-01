// Called by the overlay painter. The app owns the live options vector.
// The copy below contains only module labels, never callbacks or tool data.
static std::vector<Option> modules;
static int origin=0;
static void rememberModules(int selected){
    origin=selected;
    modules.clear();
    modules.reserve(options.size());
    for(const auto &item:options) modules.emplace_back(item.label,[](){});
}
static String barText(String s){ // UTF-8 -> code page of the bitmap font
    static const char *const from[]={"ä","ö","ü","Ä","Ö","Ü","ß"};
    static const char *const to[]={"\x84","\x94","\x81","\x8e","\x99","\x9a","\xe1"};
    for(int i=0;i<7;i++) s.replace(from[i],to[i]);
    return s;
}
static void sessionBar(const char *name,const char *status,int mode,int hold){
    const int w=tftWidth,y=UltraUI::navTop(tftHeight),h=UltraUI::navHeight;
    const int x=LiveUI::edge(w),right=w-x;
    const auto &p=SparkUI::menu();
    const uint16_t body=p.surface, red=0xf9e7;
    tft.fillRoundRect(34,y,w-68,h,h/2,body);
    tft.drawRoundRect(34,y,w-68,h,h/2,p.focus);
    const int left=(34+x)/2+3;
    tft.fillRoundRect(left-8,y+8,16,14,3,red);
    ultraText("Stopp",left,y+35,76,white,body);
    const int end=w-left;
    if(mode==LiveUI::modules){
        for(int i=-1;i<=1;i++) tft.fillCircle(end+i*10,y+15,3,p.accent);
        ultraText("Mehr",end,y+35,76,white,body);
    }else{
        ultraText("Zurück",end,y+27,76,p.accent,body);
    }
    const bool showHold=hold>=0 && hold<=1000;
    tft.fillRoundRect(x,y+4,right-x,h-8,20,p.focus);
    const int limit=(right-x-22)/12;
    String title=barText(name), line=barText(status);
    if(title.length()>limit) title=title.substring(0,limit-2)+"..";
    if(line=="Halten = beenden") line="1,2 s halten";
    if(showHold) line="Halten...";
    if(hold>1000){
        ultraText(status,w/2,y+27,right-x-16,black,p.focus);
    }else{
        if(line.length()>limit) line=line.substring(0,limit-2)+"..";
        text(title,w/2,y+9,2,black);
        text(line,w/2,y+29,2,black);
    }
    if(showHold){
        const int bw=w-130;
        tft.fillRoundRect(65,y+h+2,bw,7,3,p.surface);
        tft.fillRoundRect(65,y+h+2,max(7,bw*hold/1000),7,3,red);
    }
}
static void liveMenu(const char *name,const char *status,int mode,int hold){
    const auto v=ultraView();
    const auto &p=SparkUI::menu();
    const int w=tftWidth,h=tftHeight,cx=w/2;
    tft.setTextDatum(TL_DATUM);
    if(mode==LiveUI::modules){
        grid(6*v.page,false,&modules);
    }else{
        tft.fillScreen(black);
        String title=mode==LiveUI::restart ? "Timer neu starten?" : mode==LiveUI::change ? "Modul wechseln" : String("Mehr   /   ")+name;
        ultraText(title,cx,41,w-108,p.accent,black);
        ultraText(status,cx,80,w-80,white,black);
        if(mode==LiveUI::change && v.target>=0 && size_t(v.target)<modules.size()){
            ultraText(String("Für ")+modules[v.target].label,cx,LiveUI::top(h,0)+21,w-72,white,black);
            ultraText("erst Stopp halten",cx,LiveUI::top(h,1)+18,w-72,orange,black);
        }else if(mode==LiveUI::more && v.kind!=Activity::Timer){
            char age[48];
            snprintf(age,sizeof(age),"Laufzeit  %02lu:%02lu:%02lu",(unsigned long)(v.age/3600),
                     (unsigned long)(v.age/60%60),(unsigned long)(v.age%60));
            ultraText(age,cx,LiveUI::top(h,0)+22,w-70,white,black);
            if(v.kind==Activity::Tracker){
                int pts=0,sats=0;
                const bool fix=sscanf(status,"%d Pkt %d Sat",&pts,&sats)==2;
                const bool search=sscanf(status,"Suche %d Sat",&sats)==1;
                ultraText(fix?String(pts)+" Punkte gespeichert":search?"Suche GPS-Fix":"Warte auf GPS",cx,LiveUI::top(h,1)+22,w-70,white,black);
                if(fix || search) ultraText(String(sats)+" Satelliten",cx,LiveUI::top(h,2)+22,w-70,p.accent,black);
            }
        }
        for(int i=0;i<4;i++){
            const char *caption=nullptr;
            auto action=LiveUI::button(v,mode,i);
            switch(action){
                case QuickAction::Pause: caption=v.paused?"Fortsetzen":"Pause";break;
                case QuickAction::Plus: caption="+1 Minute";break;
                case QuickAction::Restart: caption="Neu starten";break;
                case QuickAction::Awake: caption=v.awake?"Wach: Ein":"Wach: Aus";break;
                case QuickAction::Cancel: caption="Abbrechen";break;
                case QuickAction::Confirm: caption="Ja, neu starten";break;
                default:continue;
            }
            const int y=LiveUI::top(h,i),bh=LiveUI::rowHeight(h)-8;
            const uint16_t bg=action==QuickAction::Awake && v.awake ? p.active:p.surface;
            tft.fillRoundRect(36,y,w-72,bh,16,bg);
            ultraText(caption,cx,y+bh/2,w-96,action==QuickAction::Confirm?p.focus:p.text,bg);
        }
    }
    sessionBar(name,status,mode,hold);
}
