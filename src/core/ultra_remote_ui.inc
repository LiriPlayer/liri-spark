// FB3. Included outside UltraSub after the D+ controls.
#if __has_include("ultra_remote.h")
#include "ultra_remote.h"
namespace RemoteUI {
using namespace UltraDp;
namespace R = UltraRemote;
using R::Btn;
using R::Remote;
static bool running() { return !returnToMenu && !ultraStopping(); }
static void error(const String &s) {
    if (running()) panel("Fernbedienungen","Hinweis",iAlert,"",s,nullptr,0,false);
}
static bool input(String &value,const char *title) {
    rawOn(false);
    UltraOv::end();
    String s=keyboard(value,32,title);
    s.trim();
    if (!running() || !s.length() || s=="\x1b") return false;
    value=s;
    return true;
}
struct Cursor {
    int focus=-1,top=0;
    int pick(const String &small,const String &title,const std::vector<Row> &rows) {
        if (!running()) return -1;
        focus=min(focus,int(rows.size())-1);
        int a=listScreen(small,title,rows,focus,false,&top);
        if (a>=0) focus=a;
        return a;
    }
};
static int glyph(const String &g) {
    if (g=="Power" || g=="On" || g=="Off") return iPower;
    if (g=="Stop") return iStop;
    if (g=="Ok" || g=="OK") return iCheck;
    if (g=="Menu") return iMore;
    if (g=="Back") return iBack;
    if (g=="Mode") return iGear;
    if (g=="Color") return iStar;
    if (g=="Timer") return iRestart;
    if (g=="Light" || g=="Bright" || g=="Dim") return iStarOn;
    if (g.startsWith("Fan")) return iWave;
    return iNone;
}
static void mark(const String &g,int x,int y,int size,uint16_t color) {
    if (glyph(g)) { icon(glyph(g),x,y,size,color); return; }
    Ink ink(color);
    const float k=size/24.f;
    if (g=="Up") stroke(x,y,k,{{4,16},{12,8},{20,16}},1.6f);
    if (g=="Down") stroke(x,y,k,{{4,8},{12,16},{20,8}},1.6f);
    if (g=="Left") stroke(x,y,k,{{16,4},{8,12},{16,20}},1.6f);
    if (g=="Right") stroke(x,y,k,{{8,4},{16,12},{8,20}},1.6f);
    if (g=="Plus" || g=="Minus") stroke(x,y,k,{{4,12},{20,12}},1.6f);
    if (g=="Plus") stroke(x,y,k,{{12,4},{12,20}},1.6f);
}
static bool occupied(const Btn &b) { return b.name.length() || b.sub.length() || b.glyph.length(); }
static int countKeys(const Remote &r) {
    int n=0;
    for (auto &b:r.btn) if (occupied(b)) ++n;
    return n;
}
static Box cell(int i,int n,bool warning) {
    int cols=n==1?1:n<=4?2:3, rows=(n+cols-1)/cols;
    int top=wide()?72:82, bottom=(wide()?342:427)-(warning?28:0);
    int w=(sw()-40)/cols,h=(bottom-top+8)/rows;
    return {24+i%cols*w,top+i/cols*h,w-8,h-8};
}
static void keycap(Box b,const Btn &key,bool pressed,bool selected,bool empty,int slot) {
    const bool muted=!key.playable && !empty;
    const auto &p=pal();
    const int cx=b.x+b.w/2,cy=b.y+b.h/2;
    box(b,pressed?p.active:empty?kDark:p.surface,18);
    if (selected || pressed || empty) outline(b,selected||pressed?p.accent:p.edge,18);
    const String &g=key.glyph;
    const bool symbol=glyph(g) || g=="Up" || g=="Down" || g=="Left" || g=="Right" || g=="Plus" || g=="Minus";
    const int size=min(44,b.h-34);
    if (empty) { mark("Plus",cx,cy,24,p.secondary); return; }
    if (symbol) mark(g,cx,cy-12,size,muted?kMuted:g=="Off"?kStop:p.accent);
    String label=key.name.length()?key.name:g;
    if (label.startsWith("Button") && label.length()>6 && isdigit(label[6])) label=label.substring(6);
    int font=b.h>95?F_ACT:F_TILE;
    if (UltraOv::textW(label.c_str(),font)>b.w-12) font=F_SUB;
    if (UltraOv::textW(label.c_str(),font)>b.w-12) font=F_SMALL;
    if (UltraOv::textW(label.c_str(),font)>b.w-12) label=String(slot)+" "+label;
    centred(label,cx,cy+(symbol?size/2+3:0),font,muted?kMuted:p.text,b.w-12);
    if (key.rolling) icon(iRestart,b.x+b.w-15,b.y+14,16,kStar);
}
static void learn(Remote &r,int first,bool sequence) {
    for (int i=first;running() && i<int(r.btn.size());++i) {
        if (!occupied(r.btn[i])) continue;
        if (!R::learnStart(r,i)) { error("Anlernen nicht verfügbar"); return; }
        bool next=false,seen=false;
        while (running() && !next) {
            auto state=R::learnPoll();
            if (state.done && !seen) { ultraHapticTick(); seen=true; }
            const bool listening=!state.done && !state.paused;
            const auto view=[&]()->int {
            state=R::learnPoll();
            const String step=state.step?state.step:"";
            if (listening) chooseTick=[](){return R::learnTick();};
            const int y=wide()?207:265;
            Box test{24,y,sw()/2-28,58},keep{sw()/2+4,y,sw()/2-28,58},retry{24,y+66,sw()-48,58};
            const int chosen=choose("Anlernen",[&](int p){
                UltraDp::head("Anlernen",String(i+1)+" / "+String(r.btn.size())+"  "+r.btn[i].name);
                const int x=sw()/2,t=wide()?82:105;
                centred(state.done?"Signal empfangen":"Drücke am Original",x,t,F_TILE,pal().secondary,sw()-48);
                centred(r.btn[i].name,x,t+30,F_ACT,pal().accent,sw()-48);
                centred(step+(state.rssi?String("  ")+String(state.rssi)+" dBm":String()),x,t+59,F_SUB,pal().text,sw()-48);
                if (state.dup) centred("Wie eine andere Taste",x,t+83,F_SUB,kStar,sw()-48);
                if (state.rolling) centred("Wechselcode · evtl. nur einmalig",x,t+106,F_SUB,kStar,sw()-48);
                auto action=[&](Box b,int id,const char *s){
                    box(b,p==id?pal().active:id==2?pal().accent:pal().surface,18);
                    centred(s,b.x+b.w/2,b.y+29,F_TILE,id==2&&p!=id?kDark:pal().text,b.w-10);
                };
                if (state.done) { action(test,1,"Testen"); action(keep,2,"Behalten"); }
                action(retry,3,"Nochmals");
                footItem(footBox(0,2),iBack,"Zurück",p==4);
                centred("Überspringen",footBox(1,2).x+62,footBox(1,2).y+26,F_FOOT,pal().accent,150);
            },[&](){
                std::vector<Hit> h={{retry,3,"Nochmals"},{footBox(0,2),4,"Zurück"},{footBox(1,2),5,"Überspringen"}};
                if (state.done) { h.push_back({test,1,"Testen"}); h.push_back({keep,2,"Behalten"}); }
                return h;
            });
            chooseTick=nullptr;
            return chosen;
            };
            const int a=listening?R::learnListen(view):view();
            if (a==R::learnFailed) { R::learnCancel(); error("Empfang nicht möglich"); return; }
            if (a==Refresh || a==SwipeNext || a==SwipePrev) continue;
            if (a==1) {
                // Never send an older assignment as a test of the new capture.
                #ifdef ULTRA_REMOTE_LEARN_TEST
                if (const char *e=R::learnTest()) error(e);
                #else
                error("Test erst nach Behalten im Tastenfeld möglich");
                #endif
            } else if (a==2) {
                if (R::learnKeep()) next=true; else error("Speichern fehlgeschlagen");
            } else if (a==3) {
                if (!R::learnRetry()) { R::learnCancel(); error("Neustart fehlgeschlagen"); return; }
                seen=false;
            } else { R::learnCancel(); if (a!=5) return; next=true; }
        }
        if (!next) R::learnCancel();
        if (!sequence) return;
    }
}
static bool persist(Remote &r) {
    if (R::save(r)) return true;
    error("Speichern fehlgeschlagen");
    return false;
}
static bool keyMenu(Remote &r,int i) {
    Cursor c;
    while (running()) {
        Btn b=r.btn[i];
        int a=c.pick(r.name,b.name,{{iRadio,"Anlernen","Vom Original",0},{iFile,"Datei wählen",".sub auf SD",0},
            {iEdit,"Name",b.name,0},{iStar,"Symbol",b.glyph,0},{iMove,"Verschieben","Ziel antippen",0},{iDel,"Taste löschen","",kStop}});
        if (a<0) return false;
        if (a==0) { learn(r,i,false); continue; }
        if (a==1) {
            UltraOv::end();
            LoopSdCtx ctx;
            ctx.floor="/SubGHz";
            String path=loopSD(SD,true,"SUB",ctx.floor,false,&ctx);
            ultraChildBack=false;
            if (!running() || !path.length()) continue;
            b.sub=path;
            if (!SD.exists(path)) { error("Datei fehlt"); continue; }
            b.playable=true; // save() must validate the file and refresh protocol flags
            b.rolling=false;
        }
        if (a==2 && !input(b.name,"Tastenname")) continue;
        if (a==3) {
            const char *symbols[]={"","On","Off","Power","Up","Down","Left","Right","Ok","Stop","Plus","Minus","Light","Dim","Bright","Fan1","Fan2","Fan3","Color","Timer","Mode","Menu","Back"};
            std::vector<Row> rows;
            for (auto s:symbols) rows.push_back({glyph(s),*s?s:"Nur Text","",0});
            Cursor symbol;
            int k=symbol.pick(b.name,"Symbol",rows);
            if (k<0) continue;
            b.glyph=symbols[k];
        }
        if (a==4) return true;
        if (a==5) {
            if (!panel(r.name,"Taste löschen",iDel,b.name,"Diese Taste entfernen?","Löschen",iDel,true)) continue;
            b=Btn{};
        }
        Btn old=r.btn[i];
        r.btn[i]=b;
        if (!persist(r)) r.btn[i]=old;
        else if (a==5) break;
    }
    return false;
}
static bool grid(Remote &r,bool edit,int page=0) {
    int move=-1,focus=-1;
    while (running()) {
        int slots[48],n=0;
        for (int i=0;i<min(48,int(r.btn.size()));++i)
            if (occupied(r.btn[i])) slots[n++]=i;
        const bool compact=!edit && n<=4;
        int pages=edit?4:compact?1:1+slots[n-1]/12;
        page=constrain(page,0,pages-1);
        int count=compact?n:12;
        bool warn=false;
        auto index=[&](int j){return compact?slots[j]:page*12+j;};
        for (int j=0;j<count;++j) {
            int i=index(j);
            if (i<int(r.btn.size()) && r.btn[i].rolling) warn=true;
        }
        Box action=headRight(r.builtin?122:58);
        const char *label=r.builtin?"Zu meinen":edit?"Optionen":"Bearbeiten";
        const char *back=move>=0?"Abbruch":edit?"Fertig":"Zurück";
        String range=String(page+1)+" / "+String(pages);
        String names[12];
        auto repeat=[&](int i,bool down){ if (!edit && i<int(r.btn.size()) && r.btn[i].playable) R::hold(r,i,down); };
        int a=choose(edit?"Bearbeiten":r.name.c_str(),[&](int pressed){
            UltraDp::head(edit?"Bearbeiten":"Fernbedienung",move>=0?String("Ziel wählen"):r.name,action.w+20);
            box(action,pressed==50?pal().active:pal().surface,20);
            if (r.builtin) centred(label,action.x+action.w/2,action.y+24,F_FOOT,pal().accent,action.w-6);
            else icon(edit?iMore:iEdit,action.x+29,action.y+24,25,pal().accent);
            if (!count) centred(r.builtin?"Keine Tasten":"Über den Stift Tasten hinzufügen",sw()/2,sh()/2,F_SUB,pal().secondary,sw()-50);
            for (int j=0;j<count;++j) {
                int i=index(j);
                bool empty=i>=int(r.btn.size()) || !occupied(r.btn[i]);
                if (empty && !edit) continue;
                Btn blank{};
                keycap(cell(j,count,warn),empty?blank:r.btn[i],pressed==i,move==i || focus==i,empty,i+1);
            }
            if (warn) centred("Wechselcode · evtl. nur einmalig",sw()/2,wide()?329:414,F_SUB,kStar,sw()-50);
            footItem(footBox(0,pages>1?2:1),edit&&move<0?iCheck:iBack,back,pressed==51);
            if (pages>1) footItem(footBox(1,2),iNext,range.c_str(),pressed==52);
        },[&](){
            std::vector<Hit> h;
            for (int j=0;j<count;++j) {
                int i=index(j);
                bool empty=i>=int(r.btn.size()) || !occupied(r.btn[i]);
                if (!edit && (empty || !r.btn[i].playable)) continue;
                names[j]=empty?String("Hinzufügen ")+String(i+1):r.btn[i].name;
                if (!names[j].length()) names[j]=String("Taste ")+String(i+1);
                h.push_back({cell(j,count,warn),i,names[j].c_str()});
            }
            h.push_back({action,50,label});
            h.push_back({footBox(0,pages>1?2:1),51,back});
            if (pages>1) h.push_back({footBox(1,2),52,"Nächste Seite"});
            return h;
        },false,repeat);
        if (a==SwipeNext || a==SwipePrev || a==52) {
            page=a==52?(page+1)%pages:constrain(page+(a==SwipeNext?1:-1),0,pages-1);
            continue;
        }
        if (a<0 || a==51) {
            if (move>=0 && running()) { page=move/12; move=-1; continue; }
            return false;
        }
        if (a==50) {
            if (move>=0) { page=move/12; move=-1; continue; }
            if (r.builtin) {
                auto *copy=R::copyFromCatalog(r);
                if (!copy) error("Kopieren fehlgeschlagen");
                else { Remote local=*copy; grid(local,false,page); }
            } else if (!edit) {
                if (grid(r,true,page)) return true;
            } else {
                Cursor options;
                int k=options.pick(r.name,"Optionen",{{iEdit,"Umbenennen","",0},{iRadio,"Alle anlernen","Taste für Taste",0},{iDel,"Löschen","Ganze Fernbedienung",kStop}});
                if (k==0) { String name=r.name; if (input(name,"Name") && !R::rename(r,name)) error("Umbenennen fehlgeschlagen"); }
                if (k==1 && n) learn(r,0,true);
                if (k==2 && panel("Meine","Löschen",iDel,r.name,"Alle Tasten entfernen?","Löschen",iDel,true)) {
                    const String id=r.id;
                    if (R::remove(id)) return true;
                    error("Löschen fehlgeschlagen");
                    if (std::none_of(R::mine().begin(),R::mine().end(),[&](const Remote &v){return v.id==id;})) return true;
                }
            }
            continue;
        }
        if (a>=48 || (!edit && a>=int(r.btn.size()))) continue;
        if (!edit) {
            if (const char *e=R::send(r,a)) error(e);
            continue;
        }
        focus=a;
        int old=r.btn.size();
        if (move>=0) {
            if (a>=old) r.btn.resize(a+1);
            std::swap(r.btn[a],r.btn[move]);
            if (!persist(r)) { std::swap(r.btn[a],r.btn[move]); r.btn.resize(old); }
            move=-1;
            continue;
        }
        if (a>=old || !occupied(r.btn[a])) {
            String name;
            if (!input(name,"Neue Taste")) continue;
            if (a>=old) r.btn.resize(a+1);
            r.btn[a]=Btn{name,"","",false,false,1};
            if (!persist(r)) { r.btn[a]=Btn{}; r.btn.resize(old); continue; }
        }
        if (keyMenu(r,a)) move=a;
    }
    return false;
}
static Row row(const Remote &r) {
    const int g=glyph(r.glyph),n=countKeys(r);
    return {g?g:iPower,r.name,String(n)+(n==1?" Taste":" Tasten"),0};
}
static String modelCount(const String &cat) {
    const size_t n=R::modelCount(cat);
    return String(n)+(n==1?" Modell":" Modelle");
}
static void catalog() {
    struct Release { ~Release(){ R::releaseCatalog(); } } release;
    if (!UltraDp::open()) return;
    UltraDp::clear();
    centred("Lade Katalog ...",sw()/2,sh()/2,F_ACT,pal().text,sw()-48);
    UltraOv::show();
    UltraOv::end();
    Cursor cats;
    std::vector<Row> rows;
    for (auto &s:R::catalogCats()) rows.push_back({iFolder,s,modelCount(s),0});
    if (rows.empty()) { error("Kein Katalog auf SD"); return; }
    std::vector<Remote> models;
    String cached;
    uint32_t rev=0;
    while (running()) {
        int k=cats.pick("Fernbedienungen","Fertige",rows);
        if (k<0) return;
        const String cat=rows[k].title;
        if (cat!=cached || rev!=R::revision()) {
            std::vector<Remote>().swap(models);
            models=R::catalogList(cat);
            rev=R::revision();
            cached=cat;
        }
        if (models.empty()) { error("Keine Modelle gefunden"); continue; }
        rows[k].sub=String(models.size())+(models.size()==1?" Modell":" Modelle");
        std::vector<Row> choices;
        for (auto &m:models) choices.push_back(row(m));
        Cursor list;
        while (running()) {
            int j=list.pick("Fertige",cat,choices);
            if (j<0) break;
            Remote local=models[j];
            for (auto &b:local.btn) b.playable=b.playable && SD.exists(b.sub);
            grid(local,false);
        }
    }
}
static void createRemote() {
    Cursor c;
    std::vector<Row> rows;
    for (auto &s:R::templates()) rows.push_back({iCube,s,s=="Frei"?"Leeres Raster":"",0});
    if (rows.empty()) { error("Keine Vorlagen"); return; }
    while (running()) {
        int a=c.pick("Neu","Vorlage",rows);
        if (a<0) return;
        String name=rows[a].title=="Frei"?String():rows[a].title;
        if (!input(name,"Fernbedienung")) continue;
        auto *r=R::create(name,rows[a].title=="Frei"?String():rows[a].title);
        if (!r) { error("Anlegen fehlgeschlagen"); continue; }
        Remote local=*r;
        grid(local,true);
        return;
    }
}
static std::atomic_flag active = ATOMIC_FLAG_INIT;
struct Session { ~Session(){ active.clear(); } };
static void home() {
    if (active.test_and_set()) return;
    Session session;
    R::reload();
    if (R::loadWarning()) error("Liste unvollständig · SD, Daten oder mehr als 64");
    static std::vector<String> recent;
    const auto order=recent; // Apply recency on the next entry, preserve the caller's scroll position.
    Cursor c;
    std::vector<Row> rows;
    std::vector<String> ids;
    const std::vector<Remote> *mine=nullptr;
    uint32_t rev=0;
    String selected;
    int special=-1;
    bool reorder=true;
    while (running()) {
        if (!mine || rev!=R::revision()) { mine=&R::mine(); rev=R::revision(); reorder=true; }
        if (reorder) {
            rows.clear(); ids.clear();
            auto add=[&](const Remote &r){ ids.push_back(r.id); rows.push_back(row(r)); };
            for (auto &id:order) for (auto &r:*mine) if (id==r.id) add(r);
            for (auto &r:*mine) if (std::find(order.begin(),order.end(),r.id)==order.end()) add(r);
            rows.push_back({iEdit,"+ Neu",ids.empty()?"Noch keine eigenen":"Eigene Fernbedienung",0});
            rows.push_back({iFolder,"Fertige","Nach Kategorie",0});
            reorder=false;
        }
        if (special>=0) {
            c.focus=int(ids.size())+special;
            if (c.focus>=c.top+listPerPage()) c.top=c.focus-listPerPage()+1;
            special=-1;
        }
        if (selected.length()) {
            auto it=std::find(ids.begin(),ids.end(),selected);
            if (it!=ids.end()) c.focus=int(it-ids.begin());
            else c.focus=min(c.focus,int(ids.size()));
            if (c.focus<c.top || c.focus>=c.top+listPerPage()) c.top=max(0,c.focus);
        }
        int a=c.pick("Fernbedienungen","Meine",rows);
        if (a<0) return;
        selected="";
        if (a==int(ids.size())) { special=0; createRemote(); }
        else if (a>int(ids.size())) { special=1; catalog(); }
        else {
            selected=ids[a];
            for (auto &item:*mine) if (item.id==selected) {
                Remote local=item;
                bool removed=grid(local,false);
                recent.erase(std::remove(recent.begin(),recent.end(),selected),recent.end());
                if (!removed) recent.insert(recent.begin(),selected);
                reorder=true;
                break;
            }
        }
    }
}
} // namespace RemoteUI
void ultraRemoteUsb(const String &what) {
    if (what.startsWith("raws:")) { UltraRemote::usb(what); return; }   // test recording for the open learning screen
    if (what=="home") { RemoteUI::home(); return; }
    if (RemoteUI::active.test_and_set()) { Serial.println("[Remote] UI aktiv"); return; }
    RemoteUI::Session session;
    UltraRemote::usb(what);
}
#else
namespace RemoteUI {
static void home() {
    UltraDp::panel("Sub-GHz","Fernbedienungen",UltraDp::iAlert,"Modul fehlt","Backend noch nicht eingebaut",nullptr,0,false);
}
}
#endif
