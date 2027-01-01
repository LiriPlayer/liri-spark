#ifndef __SERIAL_CMDS_H__
#define __SERIAL_CMDS_H__

#include <Arduino.h>

extern TaskHandle_t serialcmdsTaskHandle;
// N4b: millis() since a USB command is running, 0 = none. The live sampler of the signal meter keeps the SPI bus
// it shares with the SD card; it steps aside when a command takes longer than a moment (never in a recording).
extern volatile uint32_t serialBusySince;

void startSerialCommandsHandlerTask(bool initQueues = false);

bool parseSerialCommand(const String &command, bool waitForResponse = true);
#endif
