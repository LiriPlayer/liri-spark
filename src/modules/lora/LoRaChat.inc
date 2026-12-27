// Included by LoRaRF.cpp only on the Ultra. All work runs in the chat task.
// The IRQ only signals a packet. The radio's existing airtime gate owns every TX.
#include "LoRaFragment.h"
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <new>

namespace UltraChat {
using namespace LoRaFragment;
static_assert(RADIOLIB_SX126X_MAX_PACKET_LENGTH==packetBytes, "Restore stock RadioLib SX126x packet size");

struct Session {
    Sender tx;
    Receiver rx;
    uint8_t packet[packetBytes];
    char status[46]={};
};
static Session *session=nullptr;

static void status(const char *s) {
    snprintf(session->status,sizeof(session->status),"%s",s);
    ultraToolStatus(s);
    update=true;
}

static int rows() {
    int n=(tftHeight-yStart-6)/ySpacing;
    return n<1 ? 1 : (n>maxMessages ? maxMessages : n);
}
static int bottom() {
    int n=int(messages.size())-rows();
    return n>0 ? n : 0;
}

// Wrap only the view. The log retains exactly one line per whole message.
static void showText(const String &s) {
    const int columns=(tftWidth-20)/(LW*FP);
    const size_t width=columns>8 ? size_t(columns) : 8;
    const size_t keep=2*(maxMessage/(width-3)+1)+maxMessages;
    for (size_t pos=0; pos<s.length();) {
        size_t end=pos+width;
        if (end>s.length()) end=s.length();
        while (end<s.length() && end>pos && (uint8_t(s[end])&0xc0)==0x80) --end;
        if (end==pos) ++end;
        messages.emplace_back(s.c_str()+pos,unsigned(end-pos));
        pos=end;
    }
    if (messages.size()>keep) messages.erase(messages.begin(),messages.end()-keep);
    scrollOffset=bottom();
    update=true;
}

static bool storeText(const uint8_t *text,size_t n,const char *result) {
    String line(reinterpret_cast<const char *>(text),unsigned(n));
    if (line.length()!=n) { status("RAM fehlt"); return false; }
    showText(line);
    File file=LittleFS.open("/chats.txt","a");
    const bool ok=file && file.println(line)==n+2;
    if (file) file.close();
    status(ok ? result : "Verlauf nicht gespeichert");
    return true;
}

static void failSend(const char *why) {
    session->tx.active=false;
    status(why);
    // Keep the original input for editing or a manual retry.
}

static void received(const uint8_t *b,size_t n) {
    Session &s=*session;
    if (!n) return;
    if (b[0]!=magic) {
        if (chatText(b,n)) storeText(b,n,"Empfangen");
        return;
    }
    Frame f;
    if (!f.parse(b,n)) return;
    if (f.index==receipt || f.index==request) {
        switch (s.tx.control(f)) {
            case Sender::Confirmed:
                storeText(s.tx.text,s.tx.key.length,"Empfang bestaetigt");
                msg="";
                break;
            case Sender::Repair: status("Fehlende Teile senden"); break;
            case Sender::Failed: failSend("Nicht bestaetigt"); break;
            default: break;
        }
        return;
    }
    switch (s.rx.accept(f,millis())) {
        case Receiver::Partial: {
            char info[40];
            snprintf(info,sizeof(info),"Empfang %u/%u",unsigned(s.rx.received),unsigned(s.rx.key.count()));
            status(info);
            break;
        }
        case Receiver::Complete:
            if (storeText(s.rx.text,s.rx.key.length,"Empfangen")) s.rx.commit(millis());
            break;
        case Receiver::Corrupt: status("Chat-Pruefsumme falsch"); break;
        default: break;
    }
}

static bool listen() {
    loraPacketReceived=false;
    loraInterruptEnabled=true;
    if (lora1262->startReceive()==RADIOLIB_ERR_NONE) return true;
    intlora=false;
    failSend("RX Fehler");
    return false;
}

static void receivePacket() {
    loraInterruptEnabled=false;
    loraPacketReceived=false;
    // Freeze the FIFO so the length and bytes belong to the same packet.
    const size_t n=lora1262->standby()==RADIOLIB_ERR_NONE ? lora1262->getPacketLength() : 0;
    const bool valid=n && n<=packetBytes &&
                     lora1262->readData(session->packet,n)==RADIOLIB_ERR_NONE;
    if (!listen()) return;
    if (valid) received(session->packet,n);
}

static bool sendPacket(uint8_t *data,size_t n) {
    if (!intlora || !lora1262 || ultraChatBand!=UltraTx::centerMHz || !n || n>packetBytes) return false;
    loraInterruptEnabled=false;
    const char *error=UltraTx::attempt(*lora1262,data,n,UltraTx::chatUs(n),
        [](){ return ultraStopping() || ultraOverlayBusy() || returnToMenu; });
    if (!listen()) return false;
    if (error) { status(error); return false; }
    return true;
}

static bool enqueue(String &payload) {
    const size_t n=payload.length();
    const auto *p=reinterpret_cast<const uint8_t *>(payload.c_str());
    if (!chatText(p,n)) { status("Ungueltige Nachricht"); return false; }
    // Legacy short text needs no matching fragment protocol on the other device.
    if (n<=packetBytes) {
        memcpy(session->packet,p,n);
        if (!sendPacket(session->packet,n)) return false;
        storeText(p,n,"Gesendet");
        msg="";
        return true;
    }
    if (!session->tx.begin(p,n,esp_random())) return false;
    status("Sende Nachricht");
    return true;
}

// Long messages wait for the airtime budget instead of failing. The limit itself stays in ultra_tx.h.
static bool airtime(size_t n) {
    static uint32_t shown=0;
    const uint32_t wait=UltraTx::shared().budget.wait(esp_timer_get_time(),UltraTx::chatUs(n),false);
    if (!wait) return true;
    if (millis()-shown>=1000) {
        shown=millis();
        char info[40];
        if (wait==UINT32_MAX) snprintf(info,sizeof(info),"Zeitfehler");
        else if (session->tx.active) snprintf(info,sizeof(info),"Sendezeit: %lu s, Teil %d/%u",(unsigned long)wait,
                 session->tx.pending.first(session->tx.key.count())+1,unsigned(session->tx.key.count()));
        else snprintf(info,sizeof(info),"Sendezeit: %lu s",(unsigned long)wait);
        status(info);
    }
    return false;
}

static void poll() {
    Session &s=*session;
    const uint32_t now=millis();
    if (s.rx.expire(now)) status("Empfang unvollstaendig");
    if (s.tx.timedOut(now)) failSend("Nicht bestaetigt");
    if (!intlora || loraPacketReceived || ultraOverlayBusy() || ultraStopping() || returnToMenu) return;
    // Responses have priority. Never loop waiting for permission to transmit.
    size_t n=s.rx.response(s.packet,now);
    if (n) {
        if (!airtime(n)) return;
        const uint8_t kind=s.packet[6];
        s.rx.responded(kind);
        sendPacket(s.packet,n);
        return;
    }
    n=s.tx.prepare(s.packet);
    if (!n) return;
    if (!airtime(n)) return;
    const uint8_t index=s.packet[6];
    if (!sendPacket(s.packet,n)) { s.tx.active=false; return; }
    s.tx.sent(index,millis());
    char info[40];
    snprintf(info,sizeof(info),"%s %u/%u",s.tx.waiting?"Warte auf ACK":"Sende",
             unsigned(index+1),unsigned(s.tx.key.count()));
    status(info);
}

static void compose() {
    if (session->tx.active || session->rx.active || session->rx.ack || session->rx.reply) {
        status("Uebertragung laeuft");
        return;
    }
    const size_t prefix=displayName.length()+2;
    if (prefix>=maxMessage) { status("Name zu lang"); return; }
    String input=keyboard(msg,int(maxMessage-prefix),"Message:");
    update=true;
    if (input=="\x1B" || ultraStopping() || ultraOverlayBusy() || returnToMenu) return;
    msg=std::move(input);
    if (!msg.length()) return;
    if (msg.length()>maxMessage-prefix) { status("Nachricht zu lang"); return; }
    String payload;
    if (!payload.reserve(prefix+msg.length()) || !payload.concat(displayName) ||
        !payload.concat(": ") || !payload.concat(msg)) { status("RAM fehlt"); return; }
    enqueue(payload);
}
} // namespace UltraChat
