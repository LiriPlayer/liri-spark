#pragma once
// Included only by the Ultra board after Wire and EXPANDS_LORA_RF_SW.
// XL9555 port 1 also drives touch reset. Preserve all unrelated output bits.
namespace UltraRF {
constexpr uint8_t address=0x20, inputReg=1, outputReg=3, configReg=7;
static_assert(EXPANDS_LORA_RF_SW==11,"Review XL9555 antenna wiring");
constexpr uint8_t mask=1u<<(EXPANDS_LORA_RF_SW-8);

static bool readPort(uint8_t reg,uint8_t &value){
    Wire.beginTransmission(address);
    Wire.write(reg);
    if(Wire.endTransmission(false)!=0 || Wire.requestFrom(address,size_t(1))!=1) return false;
    const int result=Wire.read();
    if(result<0) return false;
    value=uint8_t(result);
    return true;
}
static bool selectPort(bool usb){
    uint8_t cfg,out,pin;
    if(!readPort(configReg,cfg) || (cfg&mask) || !readPort(outputReg,out)) return false;
    const uint8_t next=usb ? (out&~mask) : (out|mask);
    if(next!=out){
        Wire.beginTransmission(address);
        Wire.write(outputReg);
        Wire.write(next);
        if(Wire.endTransmission()!=0 || !readPort(outputReg,out) || out!=next) return false;
    }
    return readPort(inputReg,pin) && !((pin^next)&mask);
}
}

bool ultraSelectAntenna(bool usb){
    // E4 (25.12.2026): touch, clock and motion sensor use the same bus from other tasks. Without the lock their
    // transfer could end up between our register write and read (4 of ~90 sends: "Funk nicht bereit").
    bool ok=false;
    for(int i=0;i<4 && !ok;++i){
        if(i)delay(5*i);
        inputLock();
        ok=UltraRF::selectPort(usb);
        inputUnlock();
        if(!ok)Serial.printf("[SubGHz] antenna try %d failed\n",i+1);
    }
    Serial.printf("[SubGHz] antenna=%s %s\n",usb?"USB-C":"Intern",ok?"OK":"Fehler");
    return ok;
}

// Strong Ultra override of the LoRa board hook, also checked by the chat.
bool prepareBoardLoRaRadio(){
    return ultraSelectAntenna(false);
}
