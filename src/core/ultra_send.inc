#include "ultra_tx.h"
namespace UltraSend {
using UltraPacket::bytes;
constexpr uint32_t holdMs=1500, timeoutMs=15000;
// SF9, BW125, explicit header, CRC, CR4/7, preamble 8, no LDRO.
constexpr unsigned blocks=(8*bytes+16-4*9+8+20+35)/36;
constexpr uint32_t airUs=4096*((8+8+blocks*7)*4+17)/4;
static_assert(airUs==254976,"Review profile and timing before changing packet size");
constexpr uint8_t example[bytes]={'T','W','1','4',1,1,14,'T','-','W','A','T','C','H','-','T','E','S','T',0,1,0xce,0xaf};

// Updated from the board input task and read by the foreground task under inputLock.
struct Hold {
    bool active=false,ready=false,tracking=false;
    uint32_t start=0,last=0;
    void sample(bool down,int x,int y,bool usable,uint32_t now){
        if(!active) return;
        if(!down){ready=true;tracking=false;return;}
        if(!ready) return;
        if(!usable || x<34 || x>=tftWidth-34 || y<tftHeight-85 || y>=tftHeight-17 ||
           (tracking && now-last>150)){
            tracking=false;ready=false;return;
        }
        if(!tracking){tracking=true;start=now;}
        last=now;
    }
    uint32_t elapsed(uint32_t now) const {
        return tracking && now-last<=150 ? last-start : 0;
    }
};
static Hold hold;
static void paint(unsigned number,unsigned percent){
    using namespace UltraMeter;
    GuitionCanvasGuard frame;
    const int w=tftWidth,h=tftHeight,cx=w/2;
    char title[32];
    snprintf(title,sizeof(title),"Testpaket #%u",number);
    tft.fillScreen(0);
    ultraText(title,cx,39,w-90,mint,0);
    const int top=(h-374)/2+69;
    tft.fillRoundRect(34,top,w-68,154,20,slate);
    ultraText("Profil 1   868,3 MHz",cx,top+29,w-90,white,slate);
    ultraText("LoRa   SF9   125 kHz",cx,top+61,w-90,muted,slate);
    ultraText("23 Bytes   255 ms",cx,top+93,w-90,white,slate);
    ultraText("Intern   -9 dBm",cx,top+126,w-90,orange,slate);
    ultraText("Einmal senden",cx,h-122,w-90,muted,0);
    tft.fillRoundRect(34,h-85,w-68,68,24,sea);
    tft.drawRoundRect(34,h-85,w-68,68,24,mint);
    ultraText("1,5 s halten",cx,h-51,w-100,mint,sea);
    if(percent) tft.fillRoundRect(52,h-32,max(6,int((w-104)*percent/100)),6,3,mint);
}
static bool stopped(){return returnToMenu || ultraStopping() || ultraOverlayBusy();}
static bool confirm(unsigned number){
    const uint32_t started=millis();
    ultraToolStatus("Senden 868,3");
    paint(number,0);
    inputLock();
    hold=Hold{};hold.active=true;
    inputUnlock();
    unsigned shown=0;
    bool accepted=false;
    while(!stopped() && millis()-started<timeoutMs){
        inputLock();
        const bool cancel=EscPress || SelPress || NextPagePress || PrevPagePress;
        EscPress=false;SelPress=false;NextPagePress=false;PrevPagePress=false;
        touchPoint.Clear();AnyKeyPress=false;SerialCmdPress=false;
        const auto ms=hold.elapsed(millis());
        inputUnlock();
        if(cancel) break;
        if(ms>=holdMs){accepted=true;break;}
        unsigned progress=ms*20/holdMs;
        if(shown!=progress){paint(number,progress*5);shown=progress;}
        delay(20);
    }
    inputLock();
    hold=Hold{};
    inputUnlock();
    return accepted && !stopped();
}

static const char *check(Module &mod,SX1262 &radio,uint8_t *data){
    if(UltraPacket::validate(data,bytes)) return "Paket ungueltig";
    if(radio.getTimeOnAir(bytes)!=airUs) return "Sendezeit falsch";
    const uint8_t wr[]={RADIOLIB_SX126X_CMD_WRITE_BUFFER,0};
    const uint8_t rd[]={RADIOLIB_SX126X_CMD_READ_BUFFER,0};
    uint8_t readback[bytes]={};
    if(mod.SPIwriteStream(wr,2,data,bytes)!=RADIOLIB_ERR_NONE ||
       mod.SPIreadStream(rd,2,readback,bytes)!=RADIOLIB_ERR_NONE) return "Pufferfehler";
    if(memcmp(data,readback,bytes) || UltraPacket::validate(readback,bytes)) return "Vergleich falsch";
    Serial.printf("[SubGHz] SX1262 buffer OK, %u bytes, %lu us\n",
                  unsigned(bytes),(unsigned long)airUs);
    return UltraTx::attempt(radio,readback,bytes,airUs,stopped);
}
static void openTest(const uint8_t *data,size_t n){
    if(!data && !n){data=example;n=bytes;}
    if(UltraPacket::validate(data,n)){displayError("Paket ungueltig",true);return;}
    uint8_t packet[bytes];
    memcpy(packet,data,bytes);
    bool checked=false;
    bool ok=UltraMeter::withRadio([&](Module &mod,SX1262 &radio)->const char *{
        // Initialise the driver before the common standby/sleep path, including aborts.
        const auto cfg=UltraPacket::profile();
        if(cfg.frequency!=UltraTx::centerMHz || cfg.power!=UltraTx::powerDbm) return "Profilfehler";
        if(radio.begin(cfg)!=RADIOLIB_ERR_NONE) return "SX1262 fehlt";
        if(!confirm(unsigned(packet[19])*256+packet[20])) return nullptr;
        const char *err=check(mod,radio,packet);
        checked=!err;
        return err;
    });
    if(ok && checked && !stopped()){
        ultraToolStatus("Gesendet");
        displaySuccess("Gesendet, Empfang offen",false);
        for(int i=0;i<75 && !stopped();++i) delay(20);
    }
}
} // namespace UltraSend

void ultraSubContact(bool down,int x,int y,bool usable,bool awake){
    const uint32_t now=millis();
    UltraSend::hold.sample(down,x,y,usable,now);
    UltraMeter::contact.sample(down,x,y,awake,now);
}
