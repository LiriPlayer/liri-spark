// Optional table of known repeaters, empty in the public build: names and positions belong to their owners.
// u16 count, u16 name bytes, then count x {key[4], i32 lat, i32 lon, u16 name, u8 len, u8 type} sorted by key, then names
#pragma once
#include <stdint.h>
alignas(4) static const uint8_t kMeshRelays[4] = {0, 0, 0, 0};
