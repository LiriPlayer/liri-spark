// Local view state for each navigation level, including the exact first visible row.
static int chatList(const String &small,const String &title,const std::vector<Row> &rows,int &top) {
    const int n=rows.size();
    for(;;) {
        int per=listPerPage();
        top=constrain(top,0,max(0,n-per));
        const int count=min(per,n-top);
        bool scroll=n>per;
        int a=choose(title.c_str(),[&](int p){
            listHead(small,title,scroll && (!wide() || UltraOv::textW(title.c_str(),F_TITLE)<sw()-280)?String(top+1)+"-"+String(top+count)+" / "+String(n):String());
            for(int j=0;j<count;++j) {
                const auto &r=rows[top+j];
                drawRow(listRow(j,scroll),r.ico,r.color?r.color:pal().accent,r.title,r.sub,p==j);
            }
            if(scroll) drawListBar(top,count,n);
            footItem(footBox(0,scroll?2:1),iBack,"Zurück",p==10);
            if(scroll) footItem(footBox(1,2),iNext,top+count==n?"Anfang":"Weiter",p==11);
        },[&](){
            std::vector<Hit> h;
            for(int j=0;j<count;++j) h.push_back({listRow(j,scroll),j,rows[top+j].title.c_str()});
            h.push_back({footBox(0,scroll?2:1),10,"Zurück"});
            if(scroll) { h.push_back({footBox(1,2),11,"Weiter"}); h.push_back({listBar(),12,"Position"}); }
            return h;
        },true);
        if(a==Refresh) return kListRefresh;
        if(a==Back || a==Quit || a==10) return -1;
        if(a==11) top=top+count==n?0:top+count;
        else if(a==12) top=barTarget(tapY,count,n);
        else if(a==SwipeUp || a==SwipeNext) top+=a==SwipeUp?scrollStep():per;
        else if(a==SwipeDown || a==SwipePrev) top-=a==SwipeDown?scrollStep():per;
        else if(a>=0 && a<count) return top+a;
    }
}
static String chatBody(const UltraMC::Msg &m) {
    String t=chatReadable(m.text);
    int end=t.indexOf(']');
    if(t.startsWith("@[") && end>2) {
        String rest=t.substring(end+1);
        rest.trim();
        t="An "+t.substring(2,end)+"\n"+rest;
    }
    return meshWrap(t,sw()-99);
}

// Snapshots live only for this MeshCore session. Never retain an iterator across a child screen.
struct MeshBook {
    std::vector<UltraMC::Chat> chats;
    std::vector<UltraMC::Contact> people;
    std::vector<UltraMC::Blocked> blocks;
    uint32_t blockRev=0;
    bool gotBlocks=false;
    void loadBlocks() {
        uint32_t rev=UltraMC::revision();
        if(gotBlocks && blockRev==rev) return;
        std::vector<UltraMC::Blocked>().swap(blocks);
        blocks=UltraMC::blocked(); blockRev=rev; gotBlocks=true;
    }
    uint32_t chatRev=0, personRev=0;
    bool gotChats=false, gotPeople=false;
    void load(bool contacts) {
        uint32_t rev=UltraMC::revision();
        if(contacts) {
            if(gotPeople && personRev==rev) return;
            std::vector<UltraMC::Contact>().swap(people);
            people=UltraMC::contacts(); personRev=rev; gotPeople=true;
        } else {
            if(gotChats && chatRev==rev) return;
            std::vector<UltraMC::Chat>().swap(chats);
            chats=UltraMC::chats(); chatRev=rev; gotChats=true;
        }
    }
    void sync(UltraMC::Chat &c) {
        load(false);
        for(auto &v:chats) if(c.direct==v.direct && !memcmp(c.key,v.key,8)) { c=v; return; }
        c.count=c.firstUnread=c.unread=c.mentions=0;
        c.last.id=0;
        c.known=c.fresh=c.blocked=c.pinned=false;
        if(c.direct) {
            load(true);
            for(auto &v:people) if(!memcmp(c.key,v.peer.key,8)) {
                c.known=true; c.fresh=v.fresh; c.pinned=v.favourite; c.room=v.peer.type==3;
                memcpy(c.name,v.peer.name,32); break;
            }
        }
    }
};
static const char *chatKind(const UltraMC::Chat &c) {
    if(c.direct && c.blocked) return "Blockiert";
    if(c.direct && c.fresh) return c.room?"Neu · Raum":"Neu · Privat";
    return c.room?"Raum":c.direct?"Privat":c.open?"Gruppe · offen":"Gruppe";
}
// Use the SDK encoder: the fixed version-7 TFT encoder truncates long URL-escaped names.
// No console callback. Only the matrix is drawn, never the URI in a Hit or title.
static void meshQR(const uint8_t *group,bool open=false) {
    if(group && panel("Gruppe teilen","QR-Code",iInfo,open?"Offene Gruppe":"Enthält den Schlüssel",
       open?"Jeder kann beitreten und mitlesen.\nDu darfst ihn allen zeigen.":"Wer ihn scannt, kann mitlesen.\nNur vertrauten Personen zeigen.","Anzeigen",iNext,false)!=1) return;
    const String link=group?UltraMC::channelLink(group):UltraMC::myLink();
    const char *title=!group?"Meine Karte":open?"Gruppe teilen":"Mit Schlüssel teilen";
    bool failed=false;
    esp_qrcode_config_t cfg{
        [](esp_qrcode_handle_t qr){
            int n=esp_qrcode_get_size(qr);
            int pitch=(footBox(0,1).y-74)/(n+8), side=(n+8)*pitch;
            int x0=(sw()-side)/2, y0=68+(footBox(0,1).y-68-side)/2;
            for(int y=0;y<side;++y) {
                auto line=UltraOv::s.px+(y0+y)*sw()+x0;
                for(int x=0;x<side;++x) {
                    int i=x/pitch-4,j=y/pitch-4;
                    line[x]=(i>=0 && j>=0 && i<n && j<n && esp_qrcode_get_module(qr,i,j))?0:0xffff;
                }
            }
        },12,ESP_QRCODE_ECC_MED};
    if(link.length()) {
        choose(title,[&](int p){
            centred(title,sw()/2,40,F_ROW,pal().text,sw()-130);
            failed=esp_qrcode_generate(&cfg,link.c_str())!=ESP_OK;
            if(failed) centred("QR nicht verfügbar",sw()/2,sh()/2,F_SUB,kMuted,sw()-60);
            footItem(footBox(0,1),iBack,"Zurück",p==0);
        },[](){return std::vector<Hit>{{footBox(0,1),0,"Zurück"}};});
    } else displayError("QR nicht verfügbar",true);
}
static void chatHistory(MeshBook &,UltraMC::Chat &,const String &author);
static void chatAuthors(MeshBook &book,UltraMC::Chat &c) {
    int top=0;
    while(!returnToMenu && !ultraStopping()) {
        MeshLive live;
        std::vector<Row> rows;
        std::vector<String> names;
        {
            auto msgs=UltraMC::messages(c.direct,c.key);
            for(auto &m:msgs) {
                String name=m.mine?"\x01":m.from;
                if(!name.length() || std::find(names.begin(),names.end(),name)!=names.end()) continue;
                int n=0;
                for(auto &v:msgs) if(m.mine==v.mine && (m.mine || !strcmp(v.from,m.from))) ++n;
                names.push_back(name);
                rows.push_back({m.mine?iSend:iRadio,m.mine?String("Ich"):chatReadable(name),
                    String(n)+(n==1?" Nachricht · ":" Nachrichten · ")+meshClock(m.time),0});
            }
        }
        if(rows.empty()) rows.push_back({iInfo,"Noch niemand","Im Chat schreiben",0});
        int a=chatList("Nach Namen · letzte 100","Hat geschrieben",rows,top);
        chooseTick=nullptr;
        if(a==kListRefresh) continue;
        if(a<0 || a>=int(names.size())) return;
        chatHistory(book,c,names[a]);
    }
}
#include "ultra_mesh_block.inc"
static bool chatInfo(MeshBook &book,UltraMC::Chat &c) {
    enum Action { Pin, Mute, Unmute, Authors, Share, Clear, Remove, Identity, Keep, Block, Restore };
    int top=0;
    while(!returnToMenu && !ultraStopping()) {
        MeshLive live;
        book.sync(c);
        if(!c.direct && !c.known) return true;
        std::vector<Row> rows;
        std::vector<Action> actions;
        auto add=[&](Action id,int ico,String name,String sub) {
            actions.push_back(id);
            rows.push_back({ico,name,sub,uint16_t(id==Block || id==Clear || id==Remove?kDanger:0)});
        };
        String title=chatReadable(c.name);
        if(c.direct) {
            add(Identity,iInfo,c.blocked?"Blockiert":!c.known?"Kontakt entfernt":c.fresh?"Neu":c.room?"Raum":"Person","Kennung "+meshHex(c.key,4));
            if(c.fresh) add(Keep,iCheck,"Behalten","In Kontakte übernehmen");
            if(c.blocked) add(Restore,iCheck,"Aufheben","Blockierung aufheben");
            else add(Block,iStop,"Blockieren","Private Nachrichten sperren");
        }
        if(c.known) add(Pin,c.pinned?iStarOn:iStar,c.direct?"Favorit":"Anheften",c.pinned?"Ein · steht oben":"Aus");
        if(!c.blocked && c.direct && !c.count) {
            // contacts() has no mute bit and chats() omits an empty private thread.
            add(Mute,iRadio,"Stumm schalten","Ausser Erwähnungen");
            add(Unmute,iRadio,"Stumm aufheben","Benachrichtigungen ein");
        } else if(!c.blocked) add(Mute,iRadio,"Stumm",c.muted?"Ein · ausser Erwähnungen":"Aus");
        if(!c.direct || c.room) add(Authors,iMore,"Hat geschrieben","Namen aus dem Verlauf");
        if(!c.direct) add(Share,iSend,"Gruppe teilen",c.open?"Jeder kann mitlesen":"QR mit Schlüssel");
        if(c.count) add(Clear,iDel,"Verlauf löschen",String(c.count)+(c.count==1?" Nachricht":" Nachrichten"));
        if(c.known && (c.direct || c.removable))
            add(Remove,iDel,c.direct?"Kontakt entfernen":"Gruppe verlassen",c.direct?"Verlauf bleibt":"Schlüssel löschen");
        int a=chatList(c.open?"Jeder kann mitlesen":"Angaben",title,rows,top);
        chooseTick=nullptr;
        if(a==kListRefresh) continue;
        if(a<0) return false;
        bool ok=true;
        switch(actions[a]) {
        case Keep: ok=UltraMC::keepContact(c.key); break;
        case Restore: ok=UltraMC::unblock(c.key); break;
        case Block: if(meshBlock(c.key,title)) return true; break;
        case Pin: ok=UltraMC::setPinned(c.direct,c.key,!c.pinned); if(ok) c.pinned=!c.pinned; break;
        case Mute: case Unmute: {
            bool empty=c.direct && !c.count;
            bool mute=empty?actions[a]==Mute:!c.muted;
            ok=UltraMC::setMuted(c.direct,c.key,mute);
            if(ok) {
                c.muted=mute;
                if(empty) panel("Angaben",title,iCheck,mute?"Stumm geschaltet":"Stumm aufgehoben","",nullptr,0,false);
            }
            break;
        }
        case Authors: chatAuthors(book,c); break;
        case Share: meshQR(c.key,c.open); break;
        case Identity: panel(chatKind(c),title,iInfo,"Kennung",meshHex(c.key,8),nullptr,0,false); break;
        case Clear:
            if(panel("Angaben",title,iDel,"Verlauf löschen?","Alle Nachrichten dieses Chats.\nNicht rückgängig zu machen.","Löschen",iDel,true)==1) {
                ok=UltraMC::clearChat(c.direct,c.key);
                if(ok) return true;
            }
            break;
        case Remove:
            if(panel("Angaben",title,iDel,c.direct?"Kontakt entfernen?":"Gruppe verlassen?",
                c.direct?"Der Verlauf bleibt.\nBeim nächsten Vorstellen\nwieder unter «Neu».":"Der Schlüssel wird gelöscht.",
                c.direct?"Entfernen":"Verlassen",iDel,true)==1) {
                ok=c.direct?UltraMC::removeContact(c.key):UltraMC::removeChannel(c.key);
                if(ok) return true;
            }
            break;
        }
        if(!ok) meshFailed("Änderung fehlgeschlagen");
    }
    return false;
}

static String chatDay(uint32_t t) {
    if(!t) return "Datum unbekannt";
    uint32_t today=time(nullptr)/86400, day=t/86400;
    if(day==today) return "Heute";
    if(day+1==today) return "Gestern";
    time_t v=t; struct tm d; gmtime_r(&v,&d);
    char s[20]; strftime(s,sizeof s,"%d.%m.%Y",&d); return s;
}
struct ChatBubble {
    int index, start, first, lines;
    bool day, fresh;
};
struct ChatSeen { uint32_t id; int lines; };
static void chatHistory(MeshBook &book,UltraMC::Chat &c,const String &author) {
    const bool filtered=author.length(), own=author=="\x01";
    bool initial=true,follow=true;
    uint32_t anchor=0,divider=0,tail=0,read=0;
    int offset=0,top=0;
    std::vector<ChatSeen> seen;
    // Messages are immutable apart from delivery status. Reuse wrap heights on swipes
    // and read ticks. Cache only the last window of IDs, never another copy of the text.
    struct Height {uint32_t id; int lines;};
    std::vector<Height> heights;
    int width=sw();
    while(!returnToMenu && !ultraStopping()) {
        MeshLive live;
        if(!filtered) book.sync(c);
        if(!c.direct && !c.known) return;
        auto msgs=UltraMC::messages(c.direct,c.key);
        if(!filtered && !divider) divider=c.firstUnread;
        String title=filtered?(own?String("Ich"):chatReadable(author)):chatReadable(c.name);
        std::vector<ChatBubble> bubbles;
        if(width!=sw()) {heights.clear();seen.clear();width=sw();}
        if(!msgs.empty()) {
            uint32_t oldest=msgs.back().id;
            auto expired=[&](const auto &v){return v.id<oldest;};
            heights.erase(std::remove_if(heights.begin(),heights.end(),expired),heights.end());
            seen.erase(std::remove_if(seen.begin(),seen.end(),expired),seen.end());
        }
        int total=0,pending=0,unreadLine=-1;
        uint32_t newest=0;
        bool truncated=c.firstUnread && !msgs.empty() && c.firstUnread<msgs.back().id;
        for(int i=int(msgs.size())-1;i>=0;--i) {
            auto &m=msgs[i];
            if(filtered && (own?!m.mine:(m.mine || author!=m.from))) continue;
            bool day=bubbles.empty() || msgs[bubbles.back().index].time/86400!=m.time/86400;
            bool fresh=divider && unreadLine<0 && !m.mine && m.id>=divider;
            if(fresh) unreadLine=total;
            int first=total+int(day || fresh);
            auto cached=std::find_if(heights.begin(),heights.end(),[&](const Height &v){return v.id==m.id;});
            int lines=2;
            if(cached!=heights.end()) lines=cached->lines;
            else {
                String body=chatBody(m);
                for(unsigned j=0;j<body.length();++j) if(body[j]=='\n') ++lines;
                heights.push_back({m.id,lines});
            }
            bubbles.push_back({i,total,first,lines,day,fresh});
            if(anchor==m.id) top=first+offset;
            total=first+lines;
            if(!m.mine && m.id>tail) ++pending;
            newest=m.id;
        }
        const int pitch=28,lift=4,start=wide()?68:80,per=(footBox(0,1).y-start-5)/pitch;
        int bottom=max(0,total-per);
        if(initial) {
            top=unreadLine<0?bottom:min(bottom,unreadLine);
            follow=top==bottom;
            tail=newest; pending=0;
            initial=false;
        }
        top=follow?bottom:constrain(top,0,bottom);
        if(top==bottom) {tail=newest; pending=0; follow=true;}
        const int y0=start+max(0,per-total)*pitch;
        const Box info{sw()-154,16,106,50},bar{sw()-21,start,14,per*pitch};
        const bool writable=!c.direct || (c.known && !c.blocked);
        const char *write=filtered && !own?"Antworten":"Schreiben";
        String news=String(pending)+" neu";
        auto area=[&](const ChatBubble &b) {
            int first=max(b.first,top),end=min(b.first+b.lines,top+per);
            // The text sits `lift` px higher than its line grid, so descenders keep clear of the lower edge.
            const int cut=b.first<top?lift:0;
            return Box{msgs[b.index].mine?50:18,y0+(first-top)*pitch-cut,sw()-76,(end-first)*pitch-4+cut};
        };
        // chooseTick runs after show(). Only advance a contiguous read prefix, including
        // all lines of long messages. A jump, a sender filter or a cancelled draw cannot mark a gap.
        bool painted=false;
        chooseTick=[&](){
            if(painted && !UltraOv::stopped() && !filtered) {
                painted=false;
                uint32_t upto=read;
                bool gap=truncated;
                for(auto &b:bubbles) {
                    auto &m=msgs[b.index];
                    if(m.mine || m.id<=read || !c.firstUnread || m.id<c.firstUnread) continue;
                    auto it=std::find_if(seen.begin(),seen.end(),[&](const ChatSeen &s){return s.id==m.id;});
                    if(it==seen.end()) {seen.push_back({m.id,0}); it=seen.end()-1;}
                    if(b.first+it->lines>=top && b.first<top+per)
                        it->lines=max(it->lines,min(b.lines,top+per-b.first));
                    if(it->lines<b.lines) gap=true;
                    if(!gap) upto=m.id;
                }
                uint32_t was=UltraMC::revision();
                if(upto>read && UltraMC::markRead(c.direct,c.key,upto)) {
                    read=upto;
                    // Our own mark changes nothing on this screen. Building it again would cut the next swipe.
                    if(was==live.seen && UltraMC::revision()==was+1) live.seen=was+1;
                    seen.erase(std::remove_if(seen.begin(),seen.end(),[&](const ChatSeen &s){return s.id<=read;}),seen.end());
                }
            }
            return live.seen!=UltraMC::revision();
        };
        int a=choose(title.c_str(),[&](int p){
            if(c.direct && !filtered) {
                txt(String(chatKind(c))+" · "+meshHex(c.key,4),64,27,F_SMALL,c.blocked?kDanger:pal().secondary,sw()-222);
                txt(title,64,51,F_ROW,kWhite,sw()-222);
            } else if(wide() && c.open && !filtered) {
                txt("Jeder kann mitlesen",68,24,F_SMALL,pal().secondary,sw()-236);
                txt(title,68,48,F_ROW,kWhite,sw()-236);
            } else head(filtered?"Nachrichten von":c.open?"Jeder kann mitlesen":chatKind(c),title,filtered && !pending?0:98);
            if(!filtered || pending) {
                box(info,p==1 || p==4?pal().active:pal().surface,20);
                centred(pending?news:String("Angaben"),info.x+53,41,F_FOOT,pal().accent,100);
            }
            if(!total) {
                centred("Noch keine Nachrichten",sw()/2,sh()/2-15,F_ROW,kMuted,sw()-60);
                centred(writable?"Tippe auf Schreiben":"Nur lesbar",sw()/2,sh()/2+18,F_SUB,pal().accent,sw()-60);
            }
            for(auto &b:bubbles) {
                auto &m=msgs[b.index];
                if(b.start<b.first && b.start>=top && b.start<top+per) {
                    int y=y0+(b.start-top)*pitch+13;
                    String label=b.day?chatDay(m.time):String();
                    if(b.fresh) label+=(label.length()?" · Neu":"Neu");
                    if(!filtered && truncated && b.start==0) label+=" · nur letzte 100";
                    int w=UltraOv::textW(label.c_str(),F_SMALL);
                    uint16_t ink=b.fresh?pal().accent:kMuted;
                    if(w<sw()-100) {
                        int l=(sw()-w)/2-12;
                        box({30,y,l-30,2},ink,1); box({sw()-l,y,l-30,2},ink,1);
                    }
                    centred(label,sw()/2,y,F_SMALL,ink,sw()-60);
                }
                Box r=area(b); if(r.h<=0) continue;
                box(r,m.mine?pal().active:pal().surface,12);
                if(p==10+b.index) outline(r,pal().accent,11);
                int y=y0+(b.first-top)*pitch+13;
                if(b.first>=top) {
                    String stamp=meshClock(m.time);
                    if(stamp.length()>5) stamp=stamp.substring(stamp.length()-5);
                    int tw=UltraOv::textW(stamp.c_str(),F_SMALL);
                    String by=chatReadable(m.from);
                    if(m.mine) {
                        by=meshState(m);
                        if(m.repeats) {
                            String relays=String(m.repeats)+"x weitergeleitet";
                            by=m.state==UltraMC::Sent?relays:by+" · "+String(m.repeats)+"x";
                        }
                    }
                    txt(by,r.x+10,y,F_SMALL,m.mine?pal().secondary:pal().accent,r.w-tw-30);
                    txt(stamp,r.x+r.w-tw-10,y,F_SMALL,kMuted);
                }
                String body=chatBody(m);
                for(int j=1,pos=0;j<b.lines;++j) {
                    int end=body.indexOf('\n',pos);
                    if(end<0) end=body.length();
                    if(b.first+j>=top && b.first+j<top+per)
                        sparkText(body.substring(pos,end),r.x+10,y+j*pitch-lift,F_SUB,j==1 && body.startsWith("An ")?pal().accent:kWhite);
                    pos=end+1;
                }
            }
            if(bottom) {
                int h=max(20,bar.h*per/total);
                box({bar.x+5,bar.y,4,bar.h},kDisabled,2);
                box({bar.x+4,bar.y+(bar.h-h)*top/bottom,6,h},pal().accent,3);
            }
            footItem(footBox(0,writable?2:1),iBack,"Zurück",p==0);
            if(writable) footItem(footBox(1,2),iEdit,write,p==2);
            painted=true;
        },[&](){
            std::vector<Hit> h={{footBox(0,writable?2:1),0,"Zurück"}};
            if(writable) h.push_back({footBox(1,2),2,write});
            if(!filtered || pending) h.push_back({info,pending?4:1,pending?news.c_str():"Angaben"});
            if(!filtered && pending) h.push_back({{60,16,sw()-220,50},1,"Angaben"});
            if(bottom) h.push_back({bar,3,"Position"});
            for(auto &b:bubbles) if(area(b).h>0) h.push_back({area(b),10+b.index,"Details"});
            return h;
        },true);
        chooseTick=nullptr;
        if(a==0 || a==Back || a==Quit) return;
        if(a==SwipeUp || a==SwipeDown) top-=swipeDy/pitch;
        if(a==SwipeNext) top+=per-1;
        if(a==SwipePrev) top-=per-1;
        if(a==4) top=bottom;
        if(a==3) {
            int thumb=max(20,bar.h*per/total);
            top=(tapY-bar.y-thumb/2)*bottom/max(1,bar.h-thumb);
        }
        top=constrain(top,0,bottom);
        follow=top==bottom;
        for(auto &b:bubbles) if(b.start<=top) {anchor=msgs[b.index].id; offset=top-b.first;}
        if(a>=10) {
            auto selected=msgs[a-10];
            std::vector<UltraMC::Msg>().swap(msgs);
            meshMessage(selected);
        } else if(a==1) {
            std::vector<UltraMC::Msg>().swap(msgs);
            if(chatInfo(book,c)) return;
        } else if(a==2) meshSend(c.direct,c.key,filtered && !own?"@["+author+"] ":String());
    }
}
