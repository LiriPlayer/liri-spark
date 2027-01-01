// 28.12.2026: Key-/Protokoll-.sub -> Impulsplan, siehe ultra_sub_key.h.
#include "ultra_sub_key.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <vector>

#include "modules/rf/protocols/rf_codes.h"
#include "modules/rf/protocols/rf_protocol_engine.h"

namespace UltraSubKey {
namespace {
// "Repeat: n" wie bei Flipper/Bruce; ohne Feld sendet Bruce 3x.
int repeatOf(const uint8_t *b, size_t n) {
    static const char field[] = "Repeat:";
    const size_t len = sizeof(field) - 1;
    for (size_t i = 0; i < n;) {
        const size_t first = i;
        while (i < n && b[i] != '\n') ++i;
        size_t end = i;
        if (i < n) ++i;
        if (end > first && b[end - 1] == '\r') --end;
        if (end - first <= len || memcmp(b + first, field, len)) continue;
        int value = 0;
        for (size_t k = first + len; k < end; ++k) {
            if (b[k] == ' ' || b[k] == '\t') {
                if (value) break;
                continue;
            }
            if (b[k] < '0' || b[k] > '9') return 3;
            value = value * 10 + (b[k] - '0');
            if (value > 20) return 20;            // rf_protocol_encode laesst hoechstens 20 zu
        }
        return value > 0 ? value : 3;
    }
    return 3;
}
} // namespace

const char *build(const uint8_t *bytes, size_t n, const UltraSub::Summary &info, UltraSubRaw::Plan &plan) {
    plan.n = 0; plan.cap = 0; plan.seg = nullptr; plan.first = 0;
    plan.spanUs = 0; plan.onUs = plan.pulses = plan.shortCount = 0; plan.shortest = UINT32_MAX;
    plan.dev = info.dev; plan.mod = plan.dev ? UltraSubRaw::Fsk : UltraSubRaw::kind(info.preset);
    if (info.raw) return "Nur Key-Dateien";                 // RAW laeuft ueber UltraSubRaw::build
    if (!bytes || !n || n > maxBytes) return "Datei zu gross";
    // Der Bruce-Parser liest einen NUL-terminierten Text.
    std::vector<char> text(n + 1);
    memcpy(text.data(), bytes, n);
    text[n] = 0;
    RfCodes code;
    if (!rf_protocol_load(text.data(), code)) return "Protokoll unbekannt";
    if (!code.encoderAvailable) return "Kein Sender dafuer";
    std::vector<int> pulses;
    if (!rf_protocol_encode(code, repeatOf(bytes, n), pulses) || pulses.empty()) return "Nicht codierbar";
    plan.seg = static_cast<int32_t *>(
        heap_caps_malloc(pulses.size() * sizeof(int32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );
    if (!plan.seg) return "RAM fehlt";
    plan.cap = pulses.size();
    for (int v : pulses)
        if (const char *e = UltraSubRaw::append(plan, v)) return e;
    const char *why = UltraSubRaw::finish(plan);
    Serial.printf(
        "[SubKey] %s bits=%d te=%d repeat=%d -> %u Segmente, %lu Impulse, %llu us%s%s\n",
        code.protocol.c_str(), code.Bit, code.te, repeatOf(bytes, n), unsigned(plan.n),
        (unsigned long)plan.pulses, (unsigned long long)plan.spanUs, why ? ", " : "", why ? why : ""
    );
    return why;
}
} // namespace UltraSubKey
