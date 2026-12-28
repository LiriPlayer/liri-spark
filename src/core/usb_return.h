#pragma once
// USB tools (U2F, clicker, wired BadUSB) move the internal USB PHY from the serial/JTAG unit to USB-OTG.
// The Arduino core only moves it back inside a restart, so the serial port stayed away after such a tool.
void usbHidEnter(); // before using HID again: PHY back to OTG, waits up to 4 s for the PC (first use: nothing to do)
void usbHidLeave(); // when the tool ends: PHY back to serial/JTAG, COM port returns without a restart
