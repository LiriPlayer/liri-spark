#include "usb_return.h"
#include <Arduino.h>
#if defined(USB_as_HID) && CONFIG_IDF_TARGET_ESP32S3
#include "soc/rtc_cntl_reg.h"
#include "soc/usb_serial_jtag_reg.h"
#include "tusb.h"

static uint32_t otgRtc = 0, otgConf = 0; // register state while OTG owned the PHY
static bool left = false;
static constexpr uint32_t kRtcMask = RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL | RTC_CNTL_USB_PAD_ENABLE;
static constexpr uint32_t kConfMask = USB_SERIAL_JTAG_PHY_SEL | USB_SERIAL_JTAG_USB_PAD_ENABLE;

void usbHidLeave() {
    if (left || !tud_inited()) return;
    tud_disconnect();
    delay(50);
    otgRtc = READ_PERI_REG(RTC_CNTL_USB_CONF_REG) & kRtcMask;
    otgConf = READ_PERI_REG(USB_SERIAL_JTAG_CONF0_REG) & kConfMask;
    // Same steps as usb_switch_to_cdc_jtag() in the core (static there) and ultra_usbdrive.inc.
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, kRtcMask);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, kConfMask);
    delay(100); // the PC has to see the unplug
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    left = true;
}

void usbHidEnter() {
    if (!left) return;
    left = false;
    Serial.printf("[USB] back to OTG rtc=%08lx conf=%08lx\n", (unsigned long)otgRtc, (unsigned long)otgConf);
    Serial.flush();
    delay(20);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    delay(100);
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, otgConf);
    SET_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, otgRtc);
    delay(300); // OTG owns the PHY and is still soft-disconnected: only now the PC sees the unplug
    tud_connect();
    delay(100);
    for (const uint32_t t0 = millis(); !tud_ready() && millis() - t0 < 4000;) delay(10);
}
#else
void usbHidEnter() {}
void usbHidLeave() {}
#endif
