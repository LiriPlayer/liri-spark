// Persist stable names, never a pointer or the current position of a module.
// The first six grid positions are the user's favourites. The full list follows.
extern volatile bool ultraOnFace, ultraPullDown;
extern void ultraUsbDrive();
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
    const char *names[]={"WLAN","Bluetooth","GPS","NFC","Dateien","System","Skripte","Weitere","Verbindung","Kabel"};
    for(unsigned i=0;i<sizeof(keys)/sizeof(*keys);++i) if(key==keys[i]) return names[i];
    return key;
}
using Items=std::vector<MenuItemInterface*>;
static Items ordered(const Items &items){
    Preferences p;
    String names;
    if(p.begin("ultra-ui",true)){names=p.getString("first6","");p.end();}
    names+="|WiFi|BLE|GPS|RFID|Files|Config|";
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
    for(auto *m:items) append(m);
    return result;
}
static void favourites(){
    Items items=ordered(mainMenu.getItems());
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
    std::swap(items[slot],items[pick]);
    String names;
    for(int i=0;i<count;++i) names+=items[i]->getName()+"|";
    Preferences p;
    bool ok=p.begin("ultra-ui",false) && p.putString("first6",names)==names.length();
    p.end();
    if(!ok)displayError("Speicherfehler",true);
}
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
        int battery=getBattery();
        rows.emplace_back("Akku: "+(battery>=0 && battery<=100?String(battery)+" %":String("--")),Energy::screen);
        rows.emplace_back("USB-Laufwerk",[](){ultraUsbDrive();});
        ultraChildBack=false;
        index=loopOptions(rows,MENU_TYPE_SUBMENU,"Schnellzugriff",index);
        if(index<0)break;
    }
}
}
void ultraQuickSettings(){Shortcuts::quick();}
void ultraFavourites(){Shortcuts::favourites();}
