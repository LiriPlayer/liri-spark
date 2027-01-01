#pragma once
#include <stdint.h>
namespace UltraTx {
// MeshCore on 869.618 MHz: 500 mW ERP, duty cycle max. 10 % (RIR1008-09). 6 min window at 9 %: max. 9.9 % in any hour.
constexpr int8_t meshDbm = 20;
constexpr unsigned long meshWindowMs = 360000;
constexpr float meshDuty = 0.09f;
}
