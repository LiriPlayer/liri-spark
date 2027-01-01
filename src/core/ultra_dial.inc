#include "ultra_glyphs.inc"
#include "ultra_spark_font.inc"
static const Glyph &glyph(char c,bool big,bool spark=false) {
    const char *alphabet=spark?SparkFont::alphabet:Watch::alphabet;
    const Glyph *glyphs=spark?SparkFont::glyphs:Watch::glyphs;
    const char *p=strchr(alphabet+(big?0:11),(unsigned char)c);
    return glyphs[p?p-alphabet:11];
}
// Blend edges against the actual surface. Low contrast glyphs get a thin outline.
static void paintLabel(const char *s,int cx,int baseline,uint16_t color,uint16_t bg,
                  bool big,uint16_t dots,int scale,bool spark) {
    const auto *runs=spark?SparkFont::runs:Watch::runs;
    using namespace DialColors;
    int width=0;
    for(auto p=s;*p;p++) width+=glyph(*p,big,spark).advance;
    auto *canvas=tft.native();
    for(int pass=0;pass<2;pass++){
        int x=-width/2;
        for(auto p=s;*p;p++){
            const Glyph &g=glyph(*p,big,spark);
            const uint16_t ink=big && *p==':'?dots:color;
            const uint16_t surface=legibleBase(ink,bg);
            const int origin=cx+x/scale;
            x+=g.advance;
            if(!pass && surface==bg)continue;
            int i=0;
            unsigned offset=g.offset;
            while(i<g.w*g.h){
                const uint8_t run=runs[offset++];
                const int alpha=run>>5, n=(run&31)+1;
                if(!alpha){i+=n;continue;}
                const uint16_t shade=blend(ink,surface,alpha);
                for(int j=0;j<n;j++,i++){
                    int u=g.x+i%g.w,v=g.y+i/g.w;
                    if(scale>1 && ((u|v)&1))continue;
                    const int px=origin+u/scale,py=baseline+v/scale;
                    if(pass)canvas->drawPixel(px,py,shade);
                    else if(alpha>=3){
                        const int d=big && scale==1?2:1;
                        canvas->drawPixel(px-d,py,surface);canvas->drawPixel(px+d,py,surface);
                        canvas->drawPixel(px,py-d,surface);canvas->drawPixel(px,py+d,surface);
                    }
                }
            }
        }
    }
}
// Keep the original font for the dimmed clock, palette preview and radio tools.
static void label(const char *s,int x,int baseline,uint16_t ink,uint16_t bg,
                  bool big=false,uint16_t dots=0,int scale=1) {
    paintLabel(s,x,baseline,ink,bg,big,dots,scale,false);
}
static int sparkWidth(const char *s) {
    int w=0;
    while(*s)w+=glyph(*s++,false,true).advance;
    return w;
}
static char dialLine[64]="";
static volatile bool dialPending=false;
// E5: Zustand fuer den neuen Zeichner (auch fuer Treffer: gleiche Tabelle wie die Zeichnung).
static UltraFace::State faceState(bool quiet,bool running){
    UltraFace::State st;
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT;
    const auto &design=SparkUI::current();
    const auto &p=SparkUI::dial();
    st.landscape=w>h; st.dim=quiet; st.style=design.face<SparkUI::Faces?design.face:0;
    // Ruheuhr: Automatisch = Motiv des Stils; Schwarz = keins (sparkUI2 dim: 0 Auto, 1..7 Motive, 8 Schwarz)
    static const uint8_t autoMotif[5]={1,4,5,6,7};
    st.motif=design.dim==SparkUI::DimAuto?autoMotif[st.style]:design.dim>=SparkUI::Schwarz?0:design.dim;
    st.accent=p.accent; st.secondary=p.secondary; st.active=p.active;
    const auto &id=design.dial.id;
    using namespace DialColors;
    if(id[Digits]<SparkUI::Auto) st.digits=SparkUI::swatches[id[Digits]].rgb;
    if(id[Colon]<SparkUI::Auto) st.colon=SparkUI::swatches[id[Colon]].rgb;
    if(id[DateInk]<SparkUI::Auto) st.date_ink=SparkUI::swatches[id[DateInk]].rgb;
    if(id[Charge]<SparkUI::Auto) st.charge=SparkUI::swatches[id[Charge]].rgb;
    st.task=running?"":nullptr;
    return st;
}
// B4: new MeshCore messages use the session field of the face: «Mesh · 2 neu», a tap opens MeshCore.
static unsigned faceNews=0;               // what the face shows right now
static bool newsChanged(){ return faceNews!=UltraMC::unread(); }
static bool menuHit(int x,int y){
    return UltraFace::menuRect(faceState(false,faceNews>0)).contains(x,y);
}
static bool newsHit(int x,int y){
    return faceNews && UltraFace::taskRect(faceState(false,true)).contains(x,y);
}
// Laufende Sitzung: Sitzungsfeld oder kleiner Menueknopf fuehren zurueck ins Werkzeug (wie bisher die Kapsel).
static bool sessionHit(int x,int y){
    const auto st=faceState(false,true);
    return UltraFace::taskRect(st).contains(x,y) || UltraFace::menuRect(st).contains(x,y);
}
static uint16_t *faceBuf=nullptr;
static int faceBufW=0,faceBufH=0;
static void dialOld(const tm &now,bool quiet,const char *tool,const char *state) {
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT;
    const int cx=w/2+(quiet?(now.tm_min%5-2)*2:0);
    const int cy=h/2+(quiet?(now.tm_min%3-1)*3:0);
    static const char *days[]={"So","Mo","Di","Mi","Do","Fr","Sa"};
    static const char *months[]={"Jan","Feb","M\344r","Apr","Mai","Jun","Jul","Aug","Sep","Okt","Nov","Dez"};
    char day[32],clock[10],charge[12];
    int hr=bruceConfig.clock24hr?now.tm_hour:(now.tm_hour+11)%12+1;
    snprintf(clock,sizeof(clock),"%02d:%02d",hr,now.tm_min);
    snprintf(day,sizeof(day),"%s \267 %d. %s%s",days[(unsigned)now.tm_wday<7?now.tm_wday:0],now.tm_mday,
             months[(unsigned)now.tm_mon<12?now.tm_mon:0],bruceConfig.clock24hr?"":now.tm_hour<12?" AM":" PM");
    const int battery=quiet?0:getBattery();
    // P2: picture background (decoded once, outside the display lock). The
    // dimmed clock always stays black.
    const bool pic=!quiet && ::ultraPicFaceReady();
    GuitionCanvasGuard frame;
    using namespace DialColors;
    const auto &design=SparkUI::current();
    const auto &c=design.dial;
    const auto &p=SparkUI::dial();
    const bool themed=design.theme!=SparkUI::Classic;
    const uint16_t bg=quiet||pic?black:c.get(Background);
    // On a picture every text gets its contrast outline as shadow.
    auto under=[&](uint16_t ink){return pic?ink:bg;};
    const uint16_t action=p.accent;
    const uint16_t digits=c.get(Digits), dots=c.get(Colon), power=c.get(Charge);
    if(pic) ::ultraPicFaceDraw(w,h);
    else tft.fillScreen(bg);
    tft.setTextDatum(TL_DATUM);
    if(quiet) {
        label(clock,cx,cy+24,digits,under(digits),true,dots);
        label(day,cx,cy+87,c.get(DateInk),under(c.get(DateInk)));
    } else {
        // Reserve upper right for the mascot. Keep 12 h suffix on the first row.
        const auto dateInk=c.get(DateInk);
        const int dateX=cx-(w>h?156:164);
        char weekday[12];
        snprintf(weekday,sizeof(weekday),"%s%s",days[(unsigned)now.tm_wday<7?now.tm_wday:0],
                 bruceConfig.clock24hr?"":now.tm_hour<12?" AM":" PM");
        snprintf(day,sizeof(day),"%d. %s",now.tm_mday,months[(unsigned)now.tm_mon<12?now.tm_mon:0]);
        auto small=[&](const char *str,int x,int base,uint16_t ink) {
            paintLabel(str,x+sparkWidth(str)/2,base,ink,under(ink),false,0,1,true);
        };
        const int dateY=h>w?cy-169:cy-145;
        small(weekday,dateX,dateY,dateInk);
        small(day,dateX,dateY+35,dateInk);
        paintLabel(clock,cx,cy+12,digits,under(digits),true,dots,1,true);
        // Centre the complete row, including the optional alarm. 14 px after the terminal.
        snprintf(charge,sizeof(charge),"%d %%",battery);
        const bool alarmOn=alarmMinute.load()>=0;
        const int textW=sparkWidth(charge),symbolW=38,gap=14;
        const int left=cx-(symbolW+gap+textW+(alarmOn?42:0))/2;
        const int mid=cy+52; // E4: Minutenleiste entfällt (Plan §7.2)
        const uint16_t base=themed?legibleBase(power,p.surface):(pic?contrast(power):legibleBase(power,bg));
        if(themed) {
            const int width=2*(cx-left)+32;
            tft.fillRoundRect(left-16,mid-20,width,40,20,base);
            tft.drawRoundRect(left-16,mid-20,width,40,20,p.edge);
        }
        tft.fillRoundRect(left-3,mid-13,44,26,6,base);
        tft.drawRoundRect(left,mid-10,34,20,5,power);
        tft.drawRoundRect(left+1,mid-9,32,18,4,power);
        tft.fillRoundRect(left+35,mid-4,3,8,1,power);
        if(battery>0) {
            const int fill=max(1,26*min(battery,100)/100);
            tft.fillRoundRect(left+4,mid-6,fill,12,min(2,fill/2),power);
        }
        if(themed)paintLabel(charge,left+symbolW+gap+textW/2,mid+10,power,base,false,0,1,true);
        else small(charge,left+symbolW+gap,mid+10,power);
        if(alarmOn) {
            int ax=left+symbolW+gap+textW+30;
            const uint16_t bell=themed?p.accent:orange;
            tft.fillCircle(ax,mid,13,themed?legibleBase(bell,base):(pic?contrast(bell):legibleBase(bell,bg)));
            tft.drawCircle(ax,mid,10,bell);
            tft.drawFastVLine(ax,mid-6,7,bell);
            tft.drawFastHLine(ax,mid,6,bell);
        }

        const uint16_t panel=themed?p.active:(pic && !tool?blend(action,black,1):sea);
        const uint16_t rim=themed?p.edge:(pic?blend(action,black,3):action);
        if(tool){
            // Running session instead of the menu button: same tap area.
            tft.fillRoundRect(cx-150,cy+92,300,66,33,panel);
            if(themed || legibleBase(panel,bg)!=bg)tft.drawRoundRect(cx-150,cy+92,300,66,33,rim);
            tft.fillCircle(cx-118,cy+125,8,orange);
            tft.setTextSize(2);
            tft.setTextColor(action,panel);
            tft.drawString(String(tool).substring(0,18),cx-98,cy+103,1);
            tft.drawString(String(state?state:"").substring(0,18),cx-98,cy+129,1);
        } else {
            // Exact same 222 x 66 hit area, less visual weight.
            tft.fillRoundRect(cx-111,cy+92,222,66,33,panel);
            tft.drawRoundRect(cx-111,cy+92,222,66,33,rim);
            const int textW=sparkWidth("Men\374"),left=cx-(22+14+textW)/2;
            for(int i=0;i<4;i++)tft.fillRoundRect(left+13*(i%2),cy+114+13*(i/2),9,9,3,action);
            paintLabel("Men\374",left+36+textW/2,cy+135,action,panel,false,0,1,true);
        }
    }
    if(quiet && tool){
        // Dimmed: keep the session visible, small and without a bright fill.
        tft.fillCircle(cx-112,cy+127,6,blend(themed?p.accent:orange,black,3));
        tft.setTextSize(2);
        tft.setTextColor(c.get(DateInk),black);
        String line=String(tool).substring(0,12)+" "+String(state?state:"").substring(0,8);
        tft.drawString(line,cx-98,cy+120,1);
    }
    tft.setTextSize(FP);
    // 13f: no Serial inside the display lock and not on every repaint. The line
    // is kept and printed by dialLog() after the lock, only when it changed.
    char sig[64];
    snprintf(sig,sizeof(sig),"[Dial] %s %s %04x %04x %04x %04x %04x%s",quiet?"dim":"active",clock,
             digits,bg,c.get(DateInk),power,dots,pic?" pic":"");
    static bool lastTool=false;
    if(strcmp(sig,dialLine) || lastTool!=(tool!=nullptr)){
        strlcpy(dialLine,sig,sizeof(dialLine));
        lastTool=tool!=nullptr;
        dialPending=true;
    }
}
static void dialLog(){
    if(!dialPending) return;
    dialPending=false;
    Serial.println(dialLine);
}

// E5/E6: neue Zifferblaetter. Hintergrund (Szene/Bild) aus dem PSRAM-Cache, alles Weitere aus
// ultra_face.h in einen eigenen Puffer, dann ein pushImage. Fehlt Speicher -> bisheriger Weg.
static void dial(const tm &now,bool quiet,const char *tool=nullptr,const char *state=nullptr,bool mail=false) {
    const int w=tftWidth,h=tftHeight+TOUCH_FOOTER_HEIGHT;
    const int battery=getBattery();
    const bool pic=!quiet && ::ultraPicFaceReady();
    // B5: loop task and UltraOverlay share faceBuf. Without the lock a dimmed face came out half black.
    GuitionCanvasGuard frame;
    if(!faceBuf || faceBufW*faceBufH<w*h){
        if(faceBuf) ::ultraPsFree(faceBuf);
        faceBuf=(uint16_t*)::ultraPsAlloc((size_t)w*h*2);
        faceBufW=faceBuf?w:0; faceBufH=faceBuf?h:0;
        UltraFace::allocHook()=::ultraPsAlloc;
    }
    const uint16_t *bgpx=pic?::ultraPicFacePixels(w,h):nullptr;
    if(!faceBuf || (pic && !bgpx)){ dialOld(now,quiet,tool,state); return; }
    static const char *days[]={"So","Mo","Di","Mi","Do","Fr","Sa"};
    static const char *months[]={"Jan","Feb","M\344r","Apr","Mai","Jun","Jul","Aug","Sep","Okt","Nov","Dez"};
    char day[32],task[48];
    snprintf(day,sizeof(day),"%s \267 %d. %s",days[(unsigned)now.tm_wday<7?now.tm_wday:0],now.tm_mday,
             months[(unsigned)now.tm_mon<12?now.tm_mon:0]);
    auto st=faceState(quiet,tool!=nullptr);
    st.mail=mail;
    st.hour=bruceConfig.clock24hr?now.tm_hour:(now.tm_hour+11)%12+1;
    st.minute=now.tm_min; st.h12=!bruceConfig.clock24hr; st.pm=now.tm_hour>=12;
    st.battery=battery; st.date=day;
    if(tool){ snprintf(task,sizeof(task),"%s%s%s",tool,state&&*state?" \267 ":"",state?state:""); st.task=task; }
    // Hintergrund: Szene oder eigenes Bild (Groesse = Bildschirm), sonst Schwarz (Zeit bleibt lesbar)
    if(bgpx) memcpy(faceBuf,bgpx,(size_t)w*h*2);
    else memset(faceBuf,0,(size_t)w*h*2);
    UltraFace::Fb fb{faceBuf,w,h};
    UltraFace::render(fb,st);
    {
        const bool swap=tft.getSwapBytes();
        tft.setSwapBytes(true);
        tft.pushImage(0,0,w,h,faceBuf);
        tft.setSwapBytes(swap);
    }
    char sig[64];
    snprintf(sig,sizeof(sig),"[Dial] %s %02d:%02d s%d m%d %s%s",quiet?"dim":"active",st.hour,st.minute,st.style,
             st.motif,bgpx?"pic":"black",tool?" tool":"");
    static bool lastTool=false;
    if(strcmp(sig,dialLine) || lastTool!=(tool!=nullptr)){
        strlcpy(dialLine,sig,sizeof(dialLine));
        lastTool=tool!=nullptr;
        dialPending=true;
    }
}
// The resting or idle face: nothing runs, so the session field is free for new messages.
static void idleDial(const tm &now,bool quiet){
    faceNews=UltraMC::unread();
    char n[12];
    if(faceNews>99) strlcpy(n,"99+",sizeof(n)); else snprintf(n,sizeof(n),"%u neu",faceNews);
    if(faceNews) dial(now,quiet,"Mesh",n,true); else dial(now,quiet);
}
