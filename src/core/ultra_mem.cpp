// Internal RAM is short on the watch, PSRAM is not (29.12.2026, vorbereitung/speicher/PLAN.md).
#if __has_include(<ultra_ui.h>)
#include <Arduino.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// The host part of the Bluetooth stack (NimBLE) lives in PSRAM: same as its own option MEM_ALLOC_MODE_EXTERNAL,
// which the precompiled sdkconfig.h does not let us set. -Wl,--wrap in the board .ini. Controller: unchanged.
extern "C" void *__wrap_nimble_platform_mem_malloc(size_t n) {
    return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
extern "C" void *__wrap_nimble_platform_mem_calloc(size_t c, size_t n) {
    return heap_caps_calloc_prefer(c, n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// Start crash (core dump 29.12.2026 16:03, also 27.12. 22:02): gpio_install_isr_service() registers its interrupt
// through the ipc task (1 KB stack, 68 bytes left). An interrupt at that moment overflows the stack. setup() already
// runs on the wanted core, so during this one call the function runs right here, on the 16 KB stack of loopTask.
static volatile TaskHandle_t direct = nullptr;
extern "C" esp_err_t __real_esp_ipc_call_blocking(uint32_t cpu, void (*fn)(void *), void *arg);
extern "C" esp_err_t __wrap_esp_ipc_call_blocking(uint32_t cpu, void (*fn)(void *), void *arg) {
    if (direct && direct == xTaskGetCurrentTaskHandle() && cpu == (uint32_t)xPortGetCoreID()) { fn(arg); return ESP_OK; }
    return __real_esp_ipc_call_blocking(cpu, fn, arg);
}
esp_err_t ultraInstallIsrService(int flags) {
    direct = xTaskGetCurrentTaskHandle();
    const esp_err_t rc = gpio_install_isr_service(flags);
    direct = nullptr;
    return rc;
}

// malloc() of at least this size goes to PSRAM (SDK: 4096). Drivers that need internal RAM ask for it by name.
// "nav mem:thr512" stores another value for tests, "nav mem:thr0" goes back to this one.
static constexpr size_t kThreshold = 4096;
static size_t threshold = 4096;
void ultraMemStart() {
    Preferences p;
    size_t v = 0;
    if (p.begin("ultra-ui", true)) { v = p.getUInt("memThr", 0); p.end(); }
    threshold = v >= 64 && v <= 16384 ? v : kThreshold;
    heap_caps_malloc_extmem_enable(threshold);
}
void ultraMemReport(const String &what) {
    if (what.startsWith("thr")) {
        Preferences p;
        if (p.begin("ultra-ui", false)) { p.putUInt("memThr", what.substring(3).toInt()); p.end(); }
        Serial.println("[Mem] gilt nach dem Neustart");
    }
    Serial.printf("[Mem] schwelle=%u intern frei=%u groesster=%u dma=%u tiefst=%u psram=%u\n", (unsigned)threshold,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (what != "tasks") return;
    const UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    auto *t = static_cast<TaskStatus_t *>(heap_caps_malloc(n * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!t) return;
    const UBaseType_t got = uxTaskGetSystemState(t, n, nullptr);
    for (UBaseType_t i = 0; i < got; ++i)
        Serial.printf("[Task] %-16s prio=%u stapel frei min=%u%s\n", t[i].pcTaskName, (unsigned)t[i].uxCurrentPriority, (unsigned)t[i].usStackHighWaterMark,
                      esp_ptr_external_ram(t[i].pxStackBase) ? " PSRAM" : "");
    heap_caps_free(t);
}

// FF17f: SD card and radio share one bus. One file operation keeps the file system lock over many blocks, so the writer of the
// frequency finder inherits the priority of whoever waits for the bus and takes it back at once: up to 193 ms until the radio
// was set. Before each block that one task now waits while the radio is being set. At most 300 ms, then it goes on anyway.
#include <diskio.h>
volatile bool ultraBusWanted = false;
volatile TaskHandle_t ultraBusYields = nullptr;
static void letRadioFirst() {
    if (!ultraBusWanted || xTaskGetCurrentTaskHandle() != ultraBusYields) return;
    for (int i = 0; i < 300 && ultraBusWanted; ++i) vTaskDelay(1);
}
extern "C" {
DRESULT __real_ff_disk_read(BYTE drive, BYTE *data, LBA_t sector, UINT count);
DRESULT __real_ff_disk_write(BYTE drive, const BYTE *data, LBA_t sector, UINT count);
DRESULT __wrap_ff_disk_read(BYTE drive, BYTE *data, LBA_t sector, UINT count) {
    letRadioFirst();
    return __real_ff_disk_read(drive, data, sector, count);
}
DRESULT __wrap_ff_disk_write(BYTE drive, const BYTE *data, LBA_t sector, UINT count) {
    letRadioFirst();
    return __real_ff_disk_write(drive, data, sector, count);
}
}
#endif
