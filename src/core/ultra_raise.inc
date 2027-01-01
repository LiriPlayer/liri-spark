#include <Wire.h>
#include "ultra_storage.h"
#include <atomic>
#include <mbedtls/sha256.h>
#include <bosch/bhi260x/bhy2.h>
#include "ultra_tilt.h"
#include "ultra_lift.h"

extern bool ultraLiftPower(bool);
namespace Raise {
static std::atomic<bool> enabled{false}; // setting «Armheben»
static std::atomic<bool> tilt{false};    // a film wants to know which way is up
static bool live() { return enabled || tilt; }
static bool rateOn=false;
static UltraTilt::Sense sense;
enum Phase { Idle, Loading, Ready, Fault };
static std::atomic<int> phase{Idle};
static bhy2_dev dev{};
static uint8_t address=0x28, channel=BHY2_SENSOR_ID_ACC;
static uint8_t fifo[768];
// checkAndRecoverSysI2CBus samples the same pins under inputLock.
// Release between transactions to service touch throughout the transfer.
struct Transfer {
    Transfer(){inputLock();}
    ~Transfer(){inputUnlock();}
};
static int8_t readReg(uint8_t reg,uint8_t *p,uint32_t n,void*) {
    Transfer guard;
    if (!live()) return -1;
    Wire.beginTransmission(address);
    Wire.write(reg);
    if(Wire.endTransmission(false)!=0 || Wire.requestFrom(address,size_t(n),true)!=n) return -1;
    for(uint32_t i=0;i<n;i++) p[i]=Wire.read();
    return 0;
}
static int8_t writeReg(uint8_t reg,const uint8_t *p,uint32_t n,void*) {
    Transfer guard;
    if (!live()) return -1;
    Wire.beginTransmission(address);
    Wire.write(reg);
    size_t written=Wire.write(p,n);
    return Wire.endTransmission()==0 && written==n ? 0 : -1;
}
static void waitUs(uint32_t n,void*) {
    if(n>=2000) delay((n+999)/1000); else delayMicroseconds(n);
}
static UltraLift::Gesture gesture;   // ultra_lift.h
static bool triggered=false;
static uint32_t samples=0;
// 25.12.2026: coarse movement for the resting clock. The position must change by ~0.3 g against the last
// reference; pulse, typing or a shaking table do not count.
static uint32_t movedAt=0;
static void movement(int x,int y,int z){
    static int rx=0,ry=0,rz=0;
    const float dx=x-rx,dy=y-ry,dz=z-rz,total=float(x)*x+float(y)*y+float(z)*z;
    if(total<10000 || dx*dx+dy*dy+dz*dz<0.09f*total)return;
    rx=x;ry=y;rz=z;movedAt=millis();
}
static void data(const bhy2_fifo_parse_data_info *f,void*) {
    if(f->data_size<6) return;
    const auto *p=f->data_ptr;
    int x=BHY2_LE2S16(p),y=BHY2_LE2S16(p+2),z=BHY2_LE2S16(p+4);
    if(++samples==1) Serial.printf("[Lift] xyz %d %d %d\n",x,y,z);
    if(tilt) sense.feed(x,y,z);
    const int turn=bruceConfigPins.rotation==1?-1:1;             // worn upside down
    if(gesture.sample(x*turn,y*turn,z,tftWidth<tftHeight)){
        triggered=true;
        Serial.printf("[Lift] look %d %d %d\n",x,y,z);
    }
    movement(x,y,z);
}
static int poll() {return bhy2_get_and_process_fifo(fifo,sizeof(fifo),&dev);}
static bool rate(bool on) {rateOn=on;return !bhy2_set_virt_sensor_cfg(channel,on?25.0f:0.0f,0,&dev);}
static bool boot(uint8_t *fw) {
    uint8_t chip=0;
    if(bhy2_init(BHY2_I2C_INTERFACE,readReg,writeReg,waitUs,64,&address,&dev)) return false;
    if(bhy2_get_chip_id(&chip,&dev) || chip!=BHI260_CHIP_ID) {
        address=0x29;
        if(bhy2_get_chip_id(&chip,&dev) || chip!=BHI260_CHIP_ID) return false;
    }
    Serial.printf("[Lift] BHI260 %02x\n",address);
    if(bhy2_soft_reset(&dev) || bhy2_set_host_interrupt_ctrl(BHY2_ICTL_DISABLE_DEBUG,&dev)
        || bhy2_set_host_intf_ctrl(BHY2_HIF_CTRL_ASYNC_STATUS_CHANNEL,&dev)) return false;
    int r=bhy2_upload_firmware_to_ram(fw,109252,nullptr,nullptr,&dev);
    if(!r) { Serial.println("[Lift] uploaded"); r=bhy2_boot_from_ram(&dev); }
    if(!r) { Serial.println("[Lift] booted"); r=poll(); }
    if(!r) { Serial.println("[Lift] FIFO"); r=bhy2_update_virtual_sensor_list(&dev); }
    if(r) {Serial.printf("[Lift] boot error %d\n",r);return false;}
    if(!bhy2_is_sensor_available(channel,&dev)) channel=BHY2_SENSOR_ID_ACC_RAW;
    if(!bhy2_is_sensor_available(channel,&dev) ||
       bhy2_register_fifo_parse_callback(channel,data,nullptr,&dev) || !rate(true)) return false;
    for(int n=0;n<15 && samples<4;n++){delay(80);if(poll()) break;}
    return rate(false) && samples>=4;
}
static void load(void *p) {
    address=0x28;
    channel=BHY2_SENSOR_ID_ACC;
    samples=0;
    bool ok=live() && ultraLiftPower(true);
    if(ok) {delay(100);ok=live() && boot(static_cast<uint8_t*>(p));}
    free(p);
    Serial.printf("[Lift] sensor %s (%lu samples)\n",ok?"ready":"unavailable",(unsigned long)samples);
    {
        Transfer guard;
        if(!ok || !live()) ultraLiftPower(false);
        phase.store(!live() ? Idle : ok ? Ready : Fault);
    }
    vTaskDelete(nullptr);
}
static void start() {
    if(!live() || phase.load()!=Idle) return;
    phase.store(Fault);
    auto *p=static_cast<uint8_t*>(heap_caps_malloc(UltraStorage::liftSize,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    bool valid=UltraStorage::readLift(LittleFS,p);
    if(valid) {
        phase.store(Loading);
        if(xTaskCreate(load,"wrist",6144,p,1,nullptr)==pdPASS) return;
    }
    free(p);
    phase.store(Fault);
    Serial.println("[Lift] file or memory error");
}
static void setEnabled(bool desired) {
    {
        Transfer guard;
        enabled.store(desired);
        if (phase.load() == Loading) return; // loader owns the rail until its final transaction
        if (!desired && !ultraLiftPower(false)) displayError("Sensor Power",false);
        phase.store(Idle);
    }
    if(desired) start();
}
static bool begin() {
    if(!live() || phase.load()!=Ready) return false;
    poll();
    gesture={}; triggered=false;
    samples=0;
    return rate(true);
}
} // namespace Raise

// ---- films: which way is up ----
// Ausfall: sensor missing, file missing or I2C errors -> ultraTiltSide() keeps returning `now`.
volatile int32_t ultraTiltFake[3]={0,0,0};   // test «nav tilt:x,y,z» (4096 = 1 g), all 0 = sensor
// before the first picture: position now, if the sensor is running already (waits up to 0.25 s)
int ultraTiltOpen(int now,bool upside) {
    using namespace Raise;
    sense.reset();
    tilt=true;
    const int fx=ultraTiltFake[0],fy=ultraTiltFake[1],fz=ultraTiltFake[2];
    if(fx || fy || fz) sense.feed(fx,fy,fz);
    else {
        if(phase.load()!=Ready || !begin()) return now;
        for(int i=0;i<10 && samples<3;i++) {delay(25);if(poll()) break;}
    }
    const int r=sense.raw();
    return r<0 || (r==1 && !upside) ? now : r;
}
// «Bewegung»: false = no sensor data; at = last time the position changed clearly
bool ultraMoveSensor(uint32_t &at) {at=Raise::movedAt;return Raise::rateOn && Raise::samples>0;}
// loads the sensor if «Armheben» has not done it yet (own task; after the player has taken its memory)
void ultraTiltLoad() {Raise::start();}
int ultraTiltSide(int now,bool upside) {
    using namespace Raise;
    static uint32_t next=0;
    static int errors=0;
    if(!tilt) return now;
    const uint32_t ms=millis();
    if(int32_t(ms-next)<0) return now;
    next=ms+80;
    const int fx=ultraTiltFake[0],fy=ultraTiltFake[1],fz=ultraTiltFake[2];
    if(fx || fy || fz) {sense.feed(fx,fy,fz);sense.feed(fx,fy,fz);}
    else {
        if(phase.load()!=Ready) return now;
        if(!rateOn) {errors=0;if(!begin()) return now;} // first time, or the resting clock has switched it off
        if(poll()) {
            if(++errors<3) return now;
            Serial.println("[Tilt] sensor errors, picture stays");
            rate(false);
            tilt=false;
            return now;
        }
        errors=0;
    }
    const int r=sense.decide(ms,now,upside);
    if(r!=now) Serial.printf("[Tilt] %d -> %d, xyz %d %d %d\n",now,r,int(sense.x),int(sense.y),int(sense.z));
    return r;
}
void ultraTiltClose() {
    using namespace Raise;
    if(rateOn && phase.load()==Ready) rate(false);
    Serial.printf("[Tilt] close, %lu samples, xyz %d %d %d\n",(unsigned long)samples,int(sense.x),int(sense.y),int(sense.z));
    Transfer guard;
    tilt=false;
    if(!enabled && phase.load()!=Loading) {if(phase.load()!=Idle) ultraLiftPower(false);phase.store(Idle);}
}
