#pragma once
// Bluetooth side of the MeshCore companion link (29.12.2026): the official MeshCore phone apps find the watch as
// "MeshCore-<name>" and talk to it in frames of at most 176 bytes. Only transport here; the commands are handled in
// ultra_mc_app.inc. Service, pairing and frame size as in MeshCore's SerialBLEInterface (MIT).
#include <Arduino.h>

namespace UltraPhone {
constexpr size_t kFrame = 176;
enum State : uint8_t { Off, NoMemory, Wifi, Ready, Pairing, Connected };

// Called by the MeshCore task only:
void service(bool want, const char *name, uint32_t pin); // starts, stops and restarts the link when due
size_t receive(uint8_t *out);                            // next frame of the app, 0 = none; room: kFrame + 1
bool send(const uint8_t *data, size_t len);              // false = nobody connected or queue full
size_t room();                                           // free places in the send queue
void restart();                                          // drops the connection, new name or PIN

// Any task:
State state();
bool connected();
// Bluetooth tools of the watch use the same stack. yield() switches the link off and waits for it; the link comes
// back by itself once nobody uses Bluetooth any more. Hold keeps it off as long as the object lives.
void yield();
struct Hold {
    Hold();
    ~Hold();
    Hold(const Hold &) = delete;
    Hold &operator=(const Hold &) = delete;
};
} // namespace UltraPhone
