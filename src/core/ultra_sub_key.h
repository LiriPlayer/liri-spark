#pragma once
// 28.12.2026: Key-/Protokoll-.sub senden (Protocol: != RAW, z. B. Princeton, CAME, NICE_FLO, KeeLoq).
// Bruces Protokoll-Encoder (rf_protocol_encode) erzeugt die Impulse, gesendet wird mit Liris
// SX1262-Player (UltraSubTx::play) samt Band-Pruefung (UltraSubRaw::txAllowed) - kein zweiter
// Sendeweg, kein Umweg ueber eine RAW-Textdatei.
#include <stddef.h>
#include <stdint.h>

#include "ultra_sub_file.h"
#include "ultra_sub_raw.h"

namespace UltraSubKey {
// Grenze von rf_protocol_encode_json; Key-Dateien sind einige hundert Byte gross.
constexpr size_t maxBytes = 16384;

// Baut aus den Dateibytes einen Sendeplan. Legt plan.seg selbst an (heap_caps_malloc, PSRAM);
// der Aufrufer gibt ihn wie bei RAW mit free() frei. Rueckgabe: Fehlertext oder nullptr.
const char *build(const uint8_t *bytes, size_t n, const UltraSub::Summary &info, UltraSubRaw::Plan &plan);
} // namespace UltraSubKey
