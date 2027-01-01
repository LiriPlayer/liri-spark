// Same list component for the two tabs and the contact picker. Retain a key and
// its screen slot so inserting newer chats never changes the return destination.
struct MeshCursor {
    int top=0,slot=0;
    bool valid=false,direct=false;
    uint8_t key[8]={};
    void remember(const uint8_t *k,bool d,int row) {
        memcpy(key,k,8); direct=d; slot=row; valid=true;
    }
};
static void meshDirectory(MeshBook &book,bool picker);
// "#Luzern" and "#luzern" are two groups with two keys; the usual spelling is lower case.
static void meshLower(String &s) {
    for(unsigned i=0;i<s.length();++i) {
        uint8_t v=s[i], before=i?s[i-1]:0;
        if((v>='A' && v<='Z') || (before==0xC3 && v>=0x80 && v<=0x9E && v!=0x97)) s.setCharAt(i,char(v+0x20));
    }
}
static void meshNew(MeshBook &book) {
    int top=0;
    std::vector<Row> rows={
        {iEdit,"Nachricht","Kontakt auswählen",0},
        {iWave,"Gruppe beitreten","#name · jeder kann mitlesen",0},
        {iCode,"Mit Schlüssel beitreten","Gruppenname und Schlüssel",0},
        {iStar,"Private Gruppe","Erstellen und per QR teilen",0},
        {iSend,"Meine Karte","QR für neue Kontakte",0}
    };
    while(!returnToMenu && !ultraStopping()) {
        int a=chatList("MeshCore","Neu",rows,top);
        if(a<0) return;
        if(a==0) { meshDirectory(book,true); continue; }
        if(a==4) { meshQR(nullptr); continue; }
        String name,key;
        if(!meshType(a==1?"#":"",31,a==1?"Offene Gruppe (#name)":"Gruppenname",name)) continue;
        if(a==1 && (!name.startsWith("#") || name.length()<2)) {displayError("Bitte #name eingeben",true);continue;}
        if(a==1) meshLower(name);
        if(a==2) {
            rawOn(false);
            key=hex_keyboard("",64,"Schlüssel (hex)");
            if(key=="\x1B" || ultraStopping() || returnToMenu) continue;
            key.replace(" ","");
            if(!key.length()) continue;
        }
        const char *err=a==3?UltraMC::newGroup(name):UltraMC::addChannel(name,key);
        if(err) {displayError(err,true);continue;}
        book.load(false);
        UltraMC::Chat created{};
        for(auto &v:book.chats) if(!v.direct && name==v.name) {created=v;break;}
        if(created.known) chatHistory(book,created,"");
    }
}
static void meshCard(Box r,bool pressed,const String &name,String meta,const String &stamp,
                     const String &preview,int unread,bool mentioned,bool pinned) {
    auto color=unread?pal().accent:pal().secondary;
    box(r,pressed?pal().active:pal().surface,18);
    int x=r.x+14,right=r.x+r.w-13;
    if(pinned) {icon(iStarOn,x+9,r.y+17,18,pal().accent); x+=24;}
    int w=UltraOv::textW(stamp.c_str(),F_SMALL);
    txt(meta,x,r.y+17,F_SMALL,color,right-x-w-8);
    if(w) txt(stamp,right-w,r.y+17,F_SMALL,kMuted);
    x=r.x+14;
    int limit=right;
    if(unread) {
        String badge=(mentioned?"@ ":"")+String(unread);
        int size=max(32,UltraOv::textW(badge.c_str(),F_SMALL)+16);
        box({right-size,r.y+29,size,26},pal().accent,13);
        centred(badge,right-size/2,r.y+42,F_SMALL,0,size-4);
        limit-=size+8;
    }
    txt(name,x,r.y+41,F_ROW,kWhite,limit-x);
    txt(preview,x,r.y+66,F_SUB,unread?pal().text:kMuted,right-x);
}
static void meshDirectory(MeshBook &book,bool picker) {
    MeshCursor cursors[4];
    int tab=0; // kept, fresh, blocked
    bool people=picker;
    while(!returnToMenu && !ultraStopping()) {
        MeshLive live;
        book.load(people);
        if(people && !picker) book.loadBlocks();
        bool fresh=people && tab==1, blocked=people && tab==2;
        MeshCursor &pos=cursors[people?1+tab:0];
        // Only indices, never a second copy of the contacts.
        std::vector<uint16_t> indices;
        int kept=0;
        if(people) {
            indices.reserve(book.people.size());
            for(size_t i=0;i<book.people.size();++i) {
                if(!book.people[i].fresh) ++kept;
                if(!blocked && book.people[i].fresh==fresh) indices.push_back(i);
            }
        }
        int n=!people?book.chats.size():blocked?book.blocks.size():indices.size();
        int per=(wide()?3:4)-(people?1:0), count=min(n,per);
        auto keyAt=[&](int i){return !people?book.chats[i].key:blocked?book.blocks[i].pub:book.people[indices[i]].peer.key;};
        auto directAt=[&](int i){return people || book.chats[i].direct;};
        if(pos.valid) {
            pos.valid=false;
            for(int i=0;i<n;++i) if(pos.direct==directAt(i) && !memcmp(pos.key,keyAt(i),8)) {
                pos.top=i-pos.slot; pos.valid=true; break;
            }
        }
        int desired=pos.top+pos.slot;
        int top=pos.top=constrain(pos.top,0,n-count);
        if(count) {
            int focus=constrain(desired,top,top+count-1);
            pos.remember(keyAt(focus),directAt(focus),focus-top);
        } else pos=MeshCursor{};
        const int pitch=people?(wide()?108:100):(wide()?91:88),y=(wide()?70:78)+(people?54:0);
        auto filter=[&](int t){int w=(sw()-44)/(picker?2:3); return Box{22+t*w,y-53,w-3,46};};
        String filters[3]={"Behalten","Neu","Blockiert"};
        if(people) {
            filters[0]+=" "+String(kept);
            filters[1]+=" "+String(book.people.size()-kept);
            filters[2]+=" "+String(book.blocks.size());
        }
        const Box tabs[3]={{sw()/2-145,16,105,50},{sw()/2-36,16,124,50},{sw()/2+92,16,52,50}};
        const Box bar{sw()-32,y,18,per*pitch-5};
        auto row=[&](int j){return Box{22,y+j*pitch,sw()-(n>per?60:44),pitch-5};};
        auto action=[&](int j,bool right){
            Box b=row(j); int w=(b.w-18)/2;
            return Box{b.x+6+(right?w+6:0),b.y+b.h-46,w,42};
        };
        auto target=[&](int j){
            Box b=row(j);
            if(fresh) b.h-=46;
            if(blocked) b=Box{b.x+b.w-122,b.y+8,116,b.h-16};
            return b;
        };
        const int thumb=max(24,bar.h*per/max(1,n));
        String labels[4];
        for(int j=0;j<count;++j) {
            int i=top+j;
            labels[j]=chatReadable(!people?book.chats[i].name:blocked?book.blocks[i].name:book.people[indices[i]].peer.name);
            if(!labels[j].length()) labels[j]=meshHex(keyAt(i),4);
        }
        const char *title=picker?"Nachricht":people?"Kontakte":"Chats";
        const int slots=blocked || (picker && n)?1:2;
        int a=choose(title,[&](int p){
            if(picker) head("Neue Nachricht","Kontakt wählen");
            else {
                for(int t=0;t<2;++t) {
                    Box b=tabs[t];
                    if(people==t || p==t) box(b,pal().active,22);
                    centred(t?"Kontakte":"Chats",b.x+b.w/2,41,F_FOOT,people==t?pal().accent:kMuted,b.w-8);
                }
                if(p==2) box(tabs[2],pal().active,21);
                icon(iGear,tabs[2].x+26,41,26,pal().accent);
            }
            if(people) for(int t=0;t<(picker?2:3);++t) {
                Box b=filter(t);
                if(t==tab || p==6+t) box(b,pal().active,16);
                centred(filters[t],b.x+b.w/2,b.y+23,F_SMALL,t==tab?pal().accent:kWhite,b.w-4);
            }
            for(int j=0;j<count;++j) {
                int i=top+j;
                if(blocked || fresh) {
                    Box b=row(j);
                    box(b,fresh && p==10+j?pal().active:pal().surface,17);
                    int type=blocked?book.blocks[i].type:book.people[indices[i]].peer.type;
                    String meta=String(type==3?"Raum":"Person")+" · "+meshHex(keyAt(i),4);
                    if(blocked) {
                        Box u=target(j);
                        auto since=book.blocks[i].since;
                        txt(meta,b.x+12,b.y+19,F_SMALL,pal().secondary,b.w-146);
                        txt(labels[j],b.x+12,b.y+45,F_ROW,kWhite,b.w-146);
                        txt(since?"Seit "+meshClock(since):String("Zeit unbekannt"),b.x+12,b.y+71,F_SMALL,kMuted,b.w-146);
                        box(u,p==10+j?pal().accent:pal().active,15);
                        centred("Aufheben",u.x+58,u.y+u.h/2,F_FOOT,p==10+j?kDark:pal().accent,110);
                    } else {
                        txt(labels[j],b.x+12,b.y+24,F_ROW,kWhite,b.w-182);
                        txt(meta,b.x+b.w-164,b.y+24,F_SMALL,pal().secondary,158);
                        for(int t=0;t<2;++t) {
                            Box u=action(j,t);
                            box(u,p==20+10*t+j?(t?kStop:pal().accent):pal().active,14);
                            centred(t?"Blockieren":"Behalten",u.x+u.w/2,u.y+21,F_FOOT,p==20+10*t+j?kDark:t?kDanger:pal().accent,u.w-6);
                        }
                    }
                } else if(people) {
                    auto &v=book.people[indices[i]]; auto &peer=v.peer;
                    String meta=peer.type==3?"Raum":"Person";
                    meta+=" · "+meshHex(peer.key,4);
                    meshCard(row(j),p==10+j,labels[j],meta,peer.heard?meshClock(peer.heard):String(),
                        peer.hops==255?String("Weg unbekannt"):meshRelays(peer.hops),v.unread,false,v.favourite);
                } else {
                    auto &v=book.chats[i]; auto &m=v.last;
                    String preview="Noch keine Nachricht";
                    if(m.id) {
                        preview=(m.mine?String("Ich"):chatReadable(m.from))+": "+chatReadable(m.text);
                        preview.replace("\n"," ");
                    }
                    String meta=chatKind(v);
                    if(v.muted) meta=v.open?"Offen · stumm":meta+" · stumm";
                    if(v.direct) meta+=" · "+meshHex(v.key,4);
                    meshCard(row(j),p==10+j,labels[j],meta,m.id?meshClock(m.time):String(),
                        preview,v.unread,v.mentions,v.pinned);
                }
            }
            if(!n) {
                centred(blocked?"Niemand blockiert":fresh?"Keine neuen Kontakte":people?"Keine behaltenen Kontakte":"Noch keine Chats",sw()/2,sh()/2-22,F_ROW,kWhite,sw()-60);
                centred(blocked?"Hier kannst du Sperren aufheben":fresh?"Neue Personen erscheinen hier":people && book.people.size()?"Sieh unter Neu nach":people?"Teile deine Karte per QR":"Tippe auf Neu",sw()/2,sh()/2+14,F_SUB,kMuted,sw()-60);
            }
            if(n>per) {
                box({bar.x+7,bar.y,4,bar.h},kDisabled,2);
                box({bar.x+6,bar.y+(bar.h-thumb)*top/(n-per),6,thumb},pal().accent,3);
            }
            footItem(footBox(0,slots),iBack,"Zurück",p==3);
            if(slots==2) footItem(footBox(1,2),people?iCode:iEdit,people?"Karte":"Neu",p==4);
        },[&](){
            std::vector<Hit> h;
            if(!picker) h={{tabs[0],0,"Chats"},{tabs[1],1,"Kontakte"},{tabs[2],2,"Funk & Einstellungen"}};
            if(people) for(int t=0;t<(picker?2:3);++t) h.push_back({filter(t),6+t,filters[t].c_str()});
            for(int j=0;j<count;++j) {
                h.push_back({target(j),10+j,blocked?"Aufheben":labels[j].c_str()});
                if(fresh) {
                    h.push_back({action(j,false),20+j,"Behalten"});
                    h.push_back({action(j,true),30+j,"Blockieren"});
                }
            }
            if(n>per) h.push_back({bar,5,"Position"});
            h.push_back({footBox(0,slots),3,"Zurück"});
            if(slots==2) h.push_back({footBox(1,2),4,people?"Meine Karte":"Neu"});
            return h;
        },true);
        chooseTick=nullptr;
        if(a==Back || a==Quit || a==3) return;
        if(a==Refresh) continue;
        if(a==0 || a==1) {people=a==1;continue;}
        if(a==2) {meshTools();continue;}
        if(a==4) {if(people) meshQR(nullptr); else meshNew(book);continue;}
        if(a>=6 && a<=8) {tab=a-6;continue;}
        if(a>=10) {
            int i=top+a%10;
            pos.remember(keyAt(i),directAt(i),a%10);
            if(blocked) {
                if(!UltraMC::unblock(pos.key)) meshFailed("Aufheben fehlgeschlagen");
                continue;
            }
            if(a>=30) {meshBlock(pos.key,labels[a%10]); continue;}
            if(a>=20) {
                if(!UltraMC::keepContact(pos.key)) meshFailed("Behalten fehlgeschlagen");
                continue;
            }
            UltraMC::Chat c{};
            if(people) {c.direct=true;memcpy(c.key,pos.key,8);}
            else c=book.chats[i];
            chatHistory(book,c,"");
            continue;
        }
        pos.valid=false; pos.slot=0;
        if(a==5) pos.top=(tapY-bar.y-thumb/2)*(n-per)/max(1,bar.h-thumb);
        if(a==SwipeUp || a==SwipeDown) pos.top+=a==SwipeUp?scrollStep():-scrollStep();
        if(a==SwipeNext || a==SwipePrev) pos.top+=a==SwipeNext?per:-per;
    }
}
static void meshHome() {
    MeshBook book;
    meshDirectory(book,false);
}
