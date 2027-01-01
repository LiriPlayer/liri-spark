// Loss is measured in whole percentage points, not mA.
// A timed pair uses the same loop in both phases, without the lift sensor.
extern int ultraDischargePercent();
namespace Energy {
constexpr uint32_t hourMs=3600000UL;
struct Pair {
    int start=0, middle=0, end=0;
    uint32_t since=0;
    constexpr bool active() const {return start && !end;}
    constexpr bool complete() const {return start && middle && end;}
    constexpr void begin(int p,uint32_t now){start=p; middle=end=0; since=now;}
    constexpr void sample(int p,uint32_t now){
        if(!active()) return;
        if(p<=15 || p>(middle?middle:start) || now-since>hourMs+20000UL){start=0;return;}
        if(now-since<hourMs) return;
        if(!middle){middle=p;since=now;}
        else end=p;
    }
};
static Pair run;
static bool armed=false;
static String status="";
static void finish(){
    if(!run.complete()){run={};status="Test abgebrochen";return;}
    uint32_t result=(run.start<<16)|(run.middle<<8)|run.end;
    Preferences p;
    bool ok=p.begin("ultra-ui",false) && p.putUInt("pair60",result)==sizeof(result);
    p.end();
    status=ok?"Test fertig":"Nur im RAM";
}
static void screen(){
    int now=ultraDischargePercent();
    Preferences p;
    uint32_t last=0;
    if(p.begin("ultra-ui",true)){last=p.getUInt("pair60",0);p.end();}
    int a=last>>16,b=(last>>8)&255,c=last&255;
    if(run.complete()){a=run.start;b=run.middle;c=run.end;}
    std::vector<Option> rows;
    rows.emplace_back(now<0?String("USB / kein Wert"):String(now)+" % Akku",[](){});
    rows.emplace_back("Test 2 x 60 min",[](){
        if(Raise::enabled){displayError("Armheben aus",true);return;}
        if(ultraDischargePercent()<40){displayError("Ohne USB, ab 40 %",true);return;}
        std::vector<Option> confirm={
            {"Abbrechen",[](){}},
            {"Start 2 Stunden",[](){armed=true;ultraLeaveModule=returnToMenu=true;}}
        };
        loopOptions(confirm,MENU_TYPE_SUBMENU,"Touch stoppt");
    });
    if(!status.isEmpty()) rows.emplace_back(status,[](){});
    if(a<=100 && a>=b && b>=c && c>15){
        rows.emplace_back("Ruheuhr -"+String(a-b)+" %/h",[](){});
        rows.emplace_back("Aus -"+String(b-c)+" %/h",[](){});
        int loss=ultraAlwaysOn?a-b:b-c;
        if(now>0 && loss>=3 && !Raise::enabled)
            rows.emplace_back("Ruhe ca. "+String(now/loss)+" h",[](){});
    }
    loopOptions(rows,MENU_TYPE_SUBMENU,"Akku");
}
} // namespace Energy
void ultraEnergyScreen(){Energy::screen();}
