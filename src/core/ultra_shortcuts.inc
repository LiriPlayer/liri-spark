// Persist stable names, never a pointer or the current position of a module.
// "first6" holds the user's order: six names from older builds, all tiles since A3 (module drag).
extern volatile bool ultraOnFace, ultraPullDown;
extern std::function<void()> ultraTitleTap;   // display.cpp (E3: title tap)
extern void ultraUsbDrive();
extern const char *ultraHeaderStatus; // E5: display.cpp (Kopf Schnellzugriff)
namespace Shortcuts {
static bool enabled(const String &name){
    if(name=="Clock" || name=="Watch") return false;
    if(name=="Config") return true;
    for(const char *s:BOARD_HIDDEN_MENUS) if(name==s) return false;
    for(const auto &s:bruceConfig.disabledMenus) if(name==s) return false;
    return true;
}
static String label(const String &key){
    const char *keys[]={"WiFi","BLE","GPS","RFID","Files","Config","JS Interpreter","Others","Connect","Wire Tools"};
    const char *names[]={"WLAN","Bluetooth","GPS","NFC","Dateien","System","Skripte","Werkzeuge","Transfer","Kabel"};
    for(unsigned i=0;i<sizeof(keys)/sizeof(*keys);++i) if(key==keys[i]) return names[i];
    return key;
}
using Items=std::vector<MenuItemInterface*>;
// S21: «Kabel» lives in Werkzeuge; it is a module tile only if chosen as one of the six favourites.
static Items ordered(const Items &items,bool all=false){
    Preferences p;
    String names;
    if(p.begin("ultra-ui",true)){names=p.getString("first6","");p.end();}
    // E3: profile «Liri» = default order of page 1; own favourites (first6) keep priority.
    names+="|Sub-GHz|Files|WiFi|RFID|GPS|Config|";
    Items result;
    auto append=[&](MenuItemInterface *m){
        if(!enabled(m->getName()))return;
        for(auto *existing:result) if(existing==m) return;
        result.push_back(m);
    };
    int from=0,to;
    while((to=names.indexOf('|',from))>=0){
        if(to>from){
            const String key=names.substring(from,to);
            for(auto *m:items) if(m->getName()==key) append(m);
        }
        from=to+1;
    }
    for(auto *m:items) if(all || m->getName()!="Wire Tools") append(m);
    return result;
}
static bool saveOrder(const Items &items){
    String names;
    for(auto *m:items) names+=m->getName()+"|";
    Preferences p;
    const bool ok=p.begin("ultra-ui",false) && p.putString("first6",names)==names.length();
    p.end();
    return ok;
}
static void favourites(){
    Items items=ordered(mainMenu.getItems(),true);
    const int count=min(6,int(items.size()));
    std::vector<Option> slots;
    for(int i=0;i<count;++i)
        slots.emplace_back(String(i+1)+" "+label(items[i]->getName()),[](){});
    int slot=loopOptions(slots,MENU_TYPE_SUBMENU,"Platz tauschen");
    if(slot<0 || slot>=count || returnToMenu) return;
    std::vector<Option> choices;
    for(auto *m:items) choices.emplace_back(label(m->getName()),[](){});
    int pick=loopOptions(choices,MENU_TYPE_SUBMENU,(String("Favorit ")+String(slot+1)).c_str());
    if(pick<0 || pick>=int(items.size()) || returnToMenu || pick==slot)return;
    // «Kabel» stays a tile only where it was chosen; swapping it out of the first six removes it again.
    const Items shown=ordered(mainMenu.getItems());
    std::swap(items[slot],items[pick]);
    Items keep;
    for(int i=0;i<int(items.size());++i){
        const bool tile=std::find(shown.begin(),shown.end(),items[i])!=shown.end();
        if(i<count || items[i]->getName()!="Wire Tools" || (tile && i!=pick)) keep.push_back(items[i]);
    }
    if(!saveOrder(keep))displayError("Speicherfehler",true);
}
// E3/B6/B7: six rows on one page; the battery sits in the title, a tap there opens the history
// (same place as System › Akku & Energie › Akkuverlauf). The 2 x 60 min test stays in that group.
static void quick(){
    int index=0;
    while(!returnToMenu && !ultraStopping()){
        std::vector<Option> rows;
        rows.emplace_back("Helligkeit: "+String(bruceConfig.bright)+" %",[](){setBrightnessMenu();});
        ultraSettings(rows);
        rows[1].selected=ultraHapticsEnabled;
        rows[2].selected=ultraAlwaysOn;
        rows[3].selected=Raise::enabled && Raise::phase.load()!=Raise::Fault;
        rows[4].label="Auszeit: "+(bruceConfig.dimmerSet?String(bruceConfig.dimmerSet)+" s":String("Aus"));
        rows.emplace_back("USB-Laufwerk",[](){ultraUsbDrive();});
        const int battery=getBattery();
        // E5 (Vorlage quick): Titel «Schnellzugriff», Akku rechts im Kopf; Tipp oben öffnet weiter den Verlauf.
        static String status;
        status=(battery>=0 && battery<=100?String(battery)+" %":String("--"));
        ultraHeaderStatus=status.c_str();
        ultraChildBack=false;
        ultraTitleTap=[](){ batteryLog(); };
        index=loopOptions(rows,MENU_TYPE_SUBMENU,"Schnellzugriff",index);
        ultraTitleTap=nullptr;
        ultraHeaderStatus=nullptr;
        if(index<0)break;
    }
}
}
// Shows the prepared `options` until Back: a tool or list opened from here returns to this menu with the same
// row selected (Zurück rule).
// N9: runs a module menu until the user goes back from it. Lists that end after one entry are opened again
// (loopOptions restores group and position); modules with their own loop end only by "back".
void ultraRunModule(MenuItemInterface *m){
    const String name=m->getName();
    const bool list=name=="BLE" || name=="RFID" || name=="GPS" || name=="LoRa" || name=="Others" || name=="Connect" || name=="Wire Tools";
    const int base=ultraBaseDepth;
    ultraBaseDepth=ultraDepth+1;
    ultraLeaveModule=false;
    const String outer=ultraModuleName;
    ultraModuleName=name;
    if(!ultraStopping())returnToMenu=false;   // left over from a USB command: the first module opened used to bounce back
    for(;;){
        ultraChildBack=ultraItemRan=false;
        const uint32_t began=millis();
        m->optionsMenu();
        const bool ended=returnToMenu,again=ultraChildBack || ended || (list && ultraItemRan);
        if((ended && ultraUnwind()) || ultraStopping() || !again)break;
        if(ended && millis()-began<300){returnToMenu=true;break;}   // nothing was shown: never spin
        Serial.printf("[Menu] back in %s\n",name.c_str());
    }
    ultraBaseDepth=base;
    ultraModuleName=outer;
}
void ultraStayInMenu(const char *title,void (*refresh)(std::vector<Option>&)){
    const std::vector<Option> rows=options;
    int index=0;
    while(!(returnToMenu && ultraUnwind()) && !ultraStopping()){
        std::vector<Option> now=rows;
        if(refresh)refresh(now);
        ultraChildBack=false;
        index=loopOptions(now,MENU_TYPE_SUBMENU,title,index);
        if(index<0)break;
    }
}
void ultraStayInMenu(const char *title){ultraStayInMenu(title,nullptr);}
void ultraCableMenu(){
    for(auto *m:mainMenu.getItems()) if(m->getName()=="Wire Tools"){ultraRunModule(m);return;}
}
// E3c · Bedienung › Module ordnen: Plätze tauschen, Module ein/aus, Profil Liri (eigene Plätze weg).
namespace Shortcuts {
static void arrange(){
    int index=0;
    while(!returnToMenu && !ultraStopping()){
        std::vector<Option> o={{"Plätze tauschen",[](){favourites();}},
                               {"Module ein/aus",[](){mainMenu.hideAppsMenu();}},
                               {"Profil Liri",[](){
            if(displayMessage("Eigene Plätze ersetzen?","Nein",nullptr,"Ja",TFT_RED)!=1)return;
            Preferences p;
            bool ok=p.begin("ultra-ui",false);
            if(ok && p.isKey("first6"))ok=p.remove("first6");
            p.end();
            if(ok)displayInfo("Profil Liri aktiv",true);
            else displayError("Speicherfehler",true);
        }}};
        index=loopOptions(o,MENU_TYPE_SUBMENU,"Module ordnen",index);
        if(index<0)break;
    }
}
}
void ultraArrange(){Shortcuts::arrange();}
void ultraQuickSettings(){Shortcuts::quick();}
void ultraFavourites(){Shortcuts::favourites();}
