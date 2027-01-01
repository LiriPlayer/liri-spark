// D+ movement display. Provider owns sampling, stable slots and 60 s history.
namespace UltraDp {
namespace Motion {
enum Phase { Search, Turn, Rest, Show, Moved, Empty };
struct Path {
    String name;
    int dbm=-100, packets=0, degrees=0, strength=0, trail=0; // 0..100, 0..4
    bool stick=false, online=true;
};
struct Frame {
    Phase phase=Search;
    int n=0, progress=0, last=-1, total=0;
    bool oriented=false, missing=false;
    Path path[20];
    uint8_t history[60]={};
};
enum Command { Start, Poll, Skip, Again, Stop };
// Return true only for visible changes. Stop must release the measurement.
static bool (*provider)(Frame &,Command)=nullptr;
static void demoFrame(Frame &f,int scene){
    f.phase=scene==0?Search:scene==1?Turn:scene==2?Rest:scene==9?Moved:scene==10?Empty:Show;
    f.progress=65; f.n=scene==8?20:scene==11?1:7;
    f.oriented=scene!=7; f.missing=scene==6;
    f.total=scene==4?76:scene==5?96:0;
    f.last=f.total?0:scene==3?-1:3;
    for(int i=0;i<f.n;i++){
        auto &p=f.path[i];
        p.name=i?String("Router ")+String(i+1):String();
        p.stick=i==2&&!f.missing;
        if(p.stick)p.name="M5StickS3";
        p.degrees=360*i/f.n; p.packets=10+i; p.dbm=-49-i;
        p.strength=(i==1||(scene==5&&i==2))?f.total:0;
        p.trail=(scene==12&&i<3)?4-i:0;
    }
    for(int i=0;i<60;i++) f.history[i]=scene==3?0:i>55?f.total:(i%19<4?70-17*(i%19):0);
}
static Box point(const Frame &f,int i){
    float a=(f.oriented?f.path[i].degrees:360.f*i/f.n)*0.017453293f;
    return {(wide()?137:205)+int(93*sinf(a))-24,(wide()?201:192)-int(93*cosf(a))-24,48,48};
}
static String label(const Path &p,int i){
    return String(i+1)+" · "+(p.name.length()?p.name:String("Unbekannt"));
}
static void radar(const Frame &f){
    const int x=wide()?137:205,y=wide()?201:192;
    int count=0;
    { Ink ink(pal().surface); ring(x,y,1,12,12,93,1); ring(x,y,1,12,12,53,1); }
    for(int i=0;i<f.n;i++){
        auto &p=f.path[i]; Box b=point(f,i); int u=b.x+24,v=b.y+24;
        count+=p.online;
        const bool active=p.online&&p.strength>0;
        uint16_t c=!p.online?kDisabled:active?pal().accent:p.trail?pal().secondary:kMuted;
        { Ink ink(active||p.trail?c:pal().surface);
          line(x,y,u,v,active?2.6f:p.trail?0.45f*p.trail:0.7f);
          if(active)ring(u,v,1,12,12,12,1.2f); }
        box({u-7,v-7,14,14},c,p.stick?3:7);
    }
    box({x-17,y-23,34,46},pal().surface,10);
    outline({x-17,y-18,34,36},kWhite,9);
    icon(iWave,x,y,22,pal().accent);
    int l=wide()?261:28,t=wide()?90:308,w=sw()-l-26;
    txt(String(count)+" Sender",l,t,F_ROW,kWhite,w);
    txt(f.missing?"Stick fehlt":f.oriented?"Grobe Richtung":"Richtung unbekannt",l,t+26,F_SMALL,f.missing?kStop:kMuted,w);
    int h=t+(wide()?66:50);
    txt(String("Gesamt  ")+String(f.total)+" %",l,h,F_ROW,pal().accent,w);
    txt(f.last<0?String("Noch keine Bewegung"):String("Zuletzt vor ")+String(f.last)+" s",l,h+24,F_SMALL,kMuted,w);
    int base=wide()?306:416;
    txt("60 s",l,base-9,F_SMALL,kMuted,52);
    for(int i=0;i<60;i++){
        int height=1+f.history[i]*(wide()?50:22)/100;
        rect(l+54+i*(w-54)/60,base-height,max(1,(w-54)/60-1),height,pal().secondary);
    }
}
}
static void motionScreen(){
    using namespace Motion;
    auto read=provider;
    const bool demo=!read;
    if(demo&&panel("WLAN","Bewegung",iRadio,"Uhr hinlegen","Erkennung noch nicht aktiv.\nVorschau mit Beispieldaten","Vorschau",iPlay,false)!=1)return;
    std::unique_ptr<Frame> state(new(std::nothrow) Frame);
    if(!state){panel("WLAN","Bewegung",iAlert,"Speicher knapp","Später erneut versuchen.","OK",iCheck,false);return;}
    Frame &f=*state;
    int scene=0,detail=-1;
    if(read){ if(!read(f,Start))return; }else demoFrame(f,scene);
    uint32_t tick=millis();
    for(;;){
        f.n=constrain(f.n,0,20);
        if(detail>=f.n||f.phase!=Show)detail=-1;
        bool action=demo||f.phase==Empty||f.phase==Turn||f.phase==Moved;
        if(!demo)chooseTick=[&](){
            if(millis()-tick<100)return false;
            tick=millis();return read(f,Poll);
        };
        int a=choose("Bewegung",[&](int pressed){
            head("WLAN",demo?"Vorschau":"Bewegung");
            if(detail>=0){
                auto &p=f.path[detail];
                icon(p.stick?iRadio:iWifi,sw()/2,sh()/2-88,44,pal().accent);
                centred(label(p,detail),sw()/2,sh()/2-30,F_TILE,kWhite,sw()-52);
                centred(p.online?String(p.dbm)+" dBm":String("Ausgefallen"),sw()/2,sh()/2+12,F_ROW,pal().accent,330);
                centred(String(p.packets)+" Pakete/s",sw()/2,sh()/2+52,F_SUB,kMuted,330);
            }else if(f.phase==Show)radar(f);
            else{
                int x=sw()/2,y=sh()/2;
                const char *names[]={"Sender suchen","Langsam im Kreis drehen","Uhr hinlegen","Bewegung","Uhr bewegt","Kein Sender"};
                const char *notes[]={"Uhr hinlegen","Uhr vor die Brust halten","Stillstand abwarten","","Messung pausiert","Kein Messweg verfügbar"};
                if(f.phase==Turn){
                    {Ink ink(pal().accent);ring(x,y-68,1,12,12,38,3,-1.57f,-1.57f+0.06283f*f.progress);}
                    centred(String(f.progress)+" %",x,y-68,F_SMALL,kWhite,70);
                }else icon(f.phase>=Moved?iAlert:iRadio,x,y-68,54,pal().accent);
                centred(names[f.phase],x,y+6,F_TILE,kWhite,sw()-42);
                centred(notes[f.phase],x,y+46,F_SUB,kMuted,sw()-42);
            }
            footItem(footBox(0,action?2:1),iBack,"Zurück",pressed==100);
            if(action)footItem(footBox(1,2),iNext,demo?"Weiter":f.phase==Turn?"Auslassen":"Neu",pressed==101);
        },[&](){
            std::vector<Hit> hits={{footBox(0,action?2:1),100,"Zurück"}};
            if(action)hits.push_back({footBox(1,2),101,"Weiter"});
            if(f.phase==Show&&detail<0)
                for(int i=0;i<f.n;i++)hits.push_back({point(f,i),i,"Sender"});
            return hits;
        });
        chooseTick=nullptr;
        if(a==Refresh)continue;
        if(a==Quit)break;
        if(a==101){
            detail=-1;
            if(demo){scene=(scene+1)%13;demoFrame(f,scene);}
            else read(f,f.phase==Turn?Skip:Again);
        }else if(a>=0&&a<f.n){
            Box b=point(f,a);
            std::vector<Row> rows;std::vector<int> ids;
            for(int i=0;i<f.n;i++){
                Box z=point(f,i);
                if(abs(z.x-b.x)<48&&abs(z.y-b.y)<48){
                    ids.push_back(i);rows.push_back({iRadio,label(f.path[i],i),String(f.path[i].dbm)+" dBm",0});
                }
            }
            int focus=0;
            int pick=ids.size()==1?0:listScreen(demo?"Vorschau":"Bewegung","Sender",rows,focus);
            if(pick==Quit)break;
            if(pick>=0&&pick<(int)ids.size())detail=ids[pick];
        }else if(detail>=0)detail=-1;
        else break;
    }
    if(read)read(f,Stop);
}
}
