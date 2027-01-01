namespace UltraPacket {
static void paint(unsigned seconds,const char *reason,int peak,bool usb){
    using namespace UltraMeter;
    GuitionCanvasGuard frame;
    const int w=tftWidth,h=tftHeight,cx=w/2,mid=(h-60)/2;
    char timer[16];
    snprintf(timer,sizeof(timer),"0:%02u",seconds);
    tft.fillScreen(0);
    header("Empfangen",timer,usb);
    char signal[32]="Pegel wird gemessen";
    if(peak) snprintf(signal,sizeof(signal),"Pegel max. %d dBm",peak);
    tft.fillRoundRect(34,mid-88,w-68,176,20,SparkUI::menu().surface);
    ultraText("868,3 MHz",cx,mid-59,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText("LoRa   SF9   125 kHz",cx,mid-24,w-90,SparkUI::menu().secondary,SparkUI::menu().surface);
    tft.drawFastHLine(58,mid,w-116,SparkUI::menu().edge);
    ultraText(signal,cx,mid+23,w-90,SparkUI::menu().text,SparkUI::menu().surface);
    ultraText(reason?reason:"Warte auf TW14",cx,mid+60,w-90,reason?orange:radioAccent(),SparkUI::menu().surface);
    tft.fillRoundRect(34,h-121,w-68,8,4,SparkUI::menu().edge);
    tft.fillRoundRect(34,h-121,(w-68)*seconds/30,8,4,radioAccent());
    tft.fillRoundRect(34,h-85,w-68,68,24,SparkUI::menu().active);
    tft.drawRoundRect(34,h-85,w-68,68,24,radioAccent());
    ultraText("Abbrechen",cx,h-51,w-100,radioAccent(),SparkUI::menu().active);
}
static bool cancel(bool &toggle){
    inputLock();
    toggle=touchPoint.pressed && UltraMeter::antennaHit(touchPoint.x,touchPoint.y);
    const bool back=EscPress || (!touchPoint.pressed && SelPress) || (touchPoint.pressed &&
        touchPoint.x>=34 && touchPoint.x<tftWidth-34 &&
        touchPoint.y>=tftHeight-85 && touchPoint.y<tftHeight-17);
    touchPoint.Clear();
    EscPress=false; SelPress=false; NextPress=false; PrevPress=false;
    NextPagePress=false; PrevPagePress=false; AnyKeyPress=false; SerialCmdPress=false;
    inputUnlock();
    return back;
}
struct Reception {
    UltraMeter::PacketBuffer storage;
    uint8_t *data=storage.data;
    int dbm=0;
    bool valid=false;
    const char *listen(Module &mod,SX1262 &radio){
        if(!data)return "RAM fehlt";
        const auto cfg=profile();
        if(radio.begin(cfg)!=RADIOLIB_ERR_NONE) return "SX1262 fehlt";
        if(radio.startReceive()!=RADIOLIB_ERR_NONE) return "Empfangsfehler";
        ultraToolStatus("RX 868,3");
        const uint32_t start=millis();
        const char *reason=nullptr;
        unsigned shown=0;
        int peak=0;
        bool usb=false;
        while(!ultraStopping() && !returnToMenu){
            bool toggle=false;
            if(cancel(toggle)) return nullptr;
            const uint32_t elapsed=millis()-start;
            if(elapsed>=windowMs){
                Serial.printf("[SubGHz] RX peak=%d dBm, no TW14\n",peak);
                return reason?reason:"Kein Testpaket";
            }
            if(toggle && !ultraOverlayBusy()){
                if(radio.standby()!=RADIOLIB_ERR_NONE || !ultraSelectAntenna(!usb)) return "Antennenfehler";
                usb=!usb;
                peak=0; shown=0; reason=nullptr;
                if(radio.startReceive()!=RADIOLIB_ERR_NONE) return "Empfangsfehler";
                ultraToolStatus(usb?"RX USB-C":"RX 868,3");
                continue;
            }
            unsigned left=(windowMs-elapsed+999)/1000;
            if(ultraOverlayBusy()) shown=0;
            else if(shown!=left){paint(left,reason,peak,usb);shown=left;}

            uint8_t flags[2]={};
            if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_IRQ_STATUS,flags,2)!=RADIOLIB_ERR_NONE)
                return "SPI Lesefehler";
            const uint16_t irq=uint16_t(flags[0])*256+flags[1];
            if(irq & RADIOLIB_SX126X_IRQ_TIMEOUT) return "Funk Timeout";
            if(irq & (RADIOLIB_SX126X_IRQ_RX_DONE|RADIOLIB_SX126X_IRQ_CRC_ERR|RADIOLIB_SX126X_IRQ_HEADER_ERR)){
                // Freeze the FIFO before checking exact length. readData alone truncates long frames.
                if(radio.standby()!=RADIOLIB_ERR_NONE) return "Funkfehler";
                uint8_t info[2]={},status[3]={},cr=0;
                bool hasCRC=false;
                if(irq & (RADIOLIB_SX126X_IRQ_CRC_ERR|RADIOLIB_SX126X_IRQ_HEADER_ERR)) reason="Funk CRC falsch";
                else if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RX_BUFFER_STATUS,info,2)!=RADIOLIB_ERR_NONE ||
                        radio.getLoRaRxHeaderInfo(&cr,&hasCRC)!=RADIOLIB_ERR_NONE) return "SPI Lesefehler";
                else if(info[0]!=bytes) reason=hasCRC?"LoRa / kein TW14":"Ohne Funk-CRC";
                else if(!hasCRC || cr!=1) reason=hasCRC?"LoRa / anderes Profil":"Ohne Funk-CRC"; // SX1262 header CR 1 = 4/5
                else {
                    const int rc=radio.readData(data,bytes);
                    if(rc==RADIOLIB_ERR_CRC_MISMATCH) reason="Funk CRC falsch";
                    else if(rc!=RADIOLIB_ERR_NONE) return "Paket Lesefehler";
                    else reason=validate(data,bytes);
                    if(!reason){
                        if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_PACKET_STATUS,status,3)!=RADIOLIB_ERR_NONE ||
                           !status[0]) return "RSSI Fehler";
                        if(millis()-start>=windowMs) return "Funk Timeout";
                        dbm=-(int(status[0])+1)/2;
                        valid=true;
                        return nullptr;
                    }
                }
                ultraToolStatus(reason);
                shown=0;
                if(radio.startReceive()!=RADIOLIB_ERR_NONE) return "Empfangsfehler";
            } else {
                // A level is not a decoded frame. Ignore missing samples, keep RX active.
                uint8_t raw=0;
                if(mod.SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST,&raw,1)==RADIOLIB_ERR_NONE && raw){
                    const int db=-(int(raw)+1)/2;
                    if(!peak || db>peak) peak=db;
                }
            }
            delay(20);
        }
        return nullptr;
    }
};
} // namespace UltraPacket
