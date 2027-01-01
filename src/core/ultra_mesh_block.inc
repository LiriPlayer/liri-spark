static void meshFailed(const char *what) {
    displayError(String(what)+". "+UltraMC::failReason(),true);
}
// Keep the confirmation tied to the selected identity, even if the list changes.
static bool meshBlock(const uint8_t *key,const String &name) {
    bool erase=false;
    while(!returnToMenu && !ultraStopping()) {
        int mid=sw()/2, y=wide()?78:102;
        Box toggle{36,y+110,sw()-72,60},go{36,y+184,sw()-72,56};
        int a=choose("Blockieren?",[&](int p){
            head("Privater Kontakt","Blockieren?");
            centred(name,mid,y+10,F_ROW,kWhite,sw()-80);
            centred(meshHex(key,8),mid,y+36,F_SMALL,pal().secondary,sw()-80);
            centred("Private Nachrichten werden verworfen.",mid,y+65,F_SUB,kWhite,sw()-48);
            centred("In Gruppen bleibt die Person sichtbar.",mid,y+90,F_SUB,kWhite,sw()-48);
            box(toggle,p==1?pal().active:pal().surface,16);
            Box check{toggle.x+14,toggle.y+18,24,24};
            outline(check,erase?kDanger:pal().accent,6);
            if(erase) icon(iCheck,check.x+12,check.y+12,20,kDanger);
            txt("Verlauf auch löschen",toggle.x+50,toggle.y+18,F_FOOT,kWhite,toggle.w-60);
            txt(erase?"Endgültig löschen":"Verlauf bleibt erhalten",toggle.x+50,toggle.y+42,F_SMALL,erase?kDanger:kMuted,toggle.w-60);
            box(go,kStop,18);
            if(p==2) outline(go,kWhite,18);
            centred(erase?"Blockieren und löschen":"Blockieren",mid,go.y+28,F_FOOT,kDark,go.w-12);
            footItem(footBox(0,1),iBack,"Zurück",p==0);
        },[&](){return std::vector<Hit>{{toggle,1,"Verlauf auch löschen"},
            {go,2,erase?"Blockieren und löschen":"Blockieren"},{footBox(0,1),0,"Zurück"}};});
        if(a==1) erase=!erase;
        else if(a==2) {
            if(UltraMC::blockContact(key,erase)) return true;
            bool blocked=false; // the block is stored first, only the deletion may have failed
            for(auto &b:UltraMC::blocked()) blocked|=!memcmp(b.pub,key,8);
            meshFailed(blocked?"Blockiert, aber Verlauf nicht gelöscht":"Blockieren fehlgeschlagen");
            return false;
        } else if(a!=Refresh) return false;
    }
    return false;
}
