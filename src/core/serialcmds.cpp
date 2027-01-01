#include "serialcmds.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "utils.h"
#include <globals.h>

QueueHandle_t cmdQueue = nullptr;
QueueHandle_t rspQueue = nullptr;
TaskHandle_t serialcmdsTaskHandle;
volatile uint32_t serialBusySince = 0;
namespace {
struct SerialBusy {
    SerialBusy() { serialBusySince = millis() | 1; }
    ~SerialBusy() { serialBusySince = 0; }
};
} // namespace

#ifdef ULTRA_QUEUE_DEPTH
#include <atomic>
#include <esp_heap_caps.h>
// FreeRTOS copies the descriptor. Ownership of text passes to the consumer on enqueue.
struct CmdPacket {
    char *text;
    size_t bytes;
    bool reply;
};
static std::atomic<size_t> queuedBytes{0};
static void releaseCommand(CmdPacket &packet) {
    free(packet.text);
    queuedBytes.fetch_sub(packet.bytes);
}
static constexpr int queueDepth = ULTRA_QUEUE_DEPTH;
#else
struct CmdPacket {
    char text[512]; // command size
};
static constexpr int queueDepth = 2;
#endif
bool parseSerialCommand(const String &command, bool waitForResponse) {
    if (!cmdQueue || !rspQueue) {
        Serial.println("Command or response queue not initialized");
        return false;
    }
#ifdef ULTRA_QUEUE_DEPTH
    if (command.length() > ULTRA_PACKET_BYTES) return false;
    CmdPacket packet{nullptr, command.length() + 1, waitForResponse};
    if (queuedBytes.fetch_add(packet.bytes) > ULTRA_QUEUE_HEAP_BYTES - packet.bytes) {
        queuedBytes.fetch_sub(packet.bytes);
        return false;
    }
    packet.text = static_cast<char *>(heap_caps_malloc(packet.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!packet.text) {
        queuedBytes.fetch_sub(packet.bytes);
        return false;
    }
    memcpy(packet.text, command.c_str(), packet.bytes);
#else
    CmdPacket packet;
    memset(&packet, 0, sizeof(packet));
    strncpy(packet.text, command.c_str(), sizeof(packet.text) - 1);
#endif

    // Enqueue the command packet for processing
    if (xQueueSend(cmdQueue, &packet, 0) != pdTRUE) {
#ifdef ULTRA_QUEUE_DEPTH
        releaseCommand(packet);
#endif
        Serial.println("Failed to send command to queue");
        return false;
    }
    if (!waitForResponse) { return true; }
    // Wait for the response
    bool result;
    if (xQueueReceive(rspQueue, &result, pdMS_TO_TICKS(20))) { return result; }
    Serial.println("Failed to receive command response");
    return false;
}

void handleSerialCommands(SerialCli &serialCli) {
    CmdPacket packet;
    if (cmdQueue && rspQueue) {
        if (xQueueReceive(cmdQueue, &packet, 0) == pdTRUE) {
            bool result;
            {
                SerialBusy busy;
                result = serialCli.parse(String(packet.text));
            }
#ifdef ULTRA_QUEUE_DEPTH
            if (packet.reply) xQueueSend(rspQueue, &result, 0);
            Serial.println("COMMAND: " + String(packet.text));
            releaseCommand(packet);
#else
            xQueueSend(rspQueue, &result, 0);
            Serial.println("COMMAND: " + String(packet.text));
#endif
            Serial.printf("[CLI] Result: %s\n", result ? "TRUE" : "FALSE");
        }
    }
    if (!serialDevice->available()) return;

    String cmd_str = serialDevice->readStringUntil('\n');
    Serial.println("COMMAND: " + cmd_str);
    {
        SerialBusy busy;
        serialCli.parse(cmd_str);
    }
    serialDevice->print("# "); // prompt

    // forced menu redrawn if the command is not "nav" or "option"
    // it allows navigation commands to be executed without returning to the menu, while other commands will
    // return to the menu after execution.
    String cmd_trimmed = cmd_str;
    cmd_trimmed.trim();
    if (!cmd_trimmed.startsWith("nav") && !cmd_trimmed.startsWith("option")) { backToMenu(); }
}

void _serialCmdsTaskLoop(void *pvParameters) {
#ifdef ULTRA_CONSOLE_BAUD
    Serial.begin(ULTRA_CONSOLE_BAUD);
#else
    Serial.begin(115200);
#endif
    while (1) {
        handleSerialCommands(serialCli);
        // handleSerialCommands() runs one command per pass, so a burst queued by
        // the BLE app used to pay the full idle tick between each one. Still always
        // yields, just sooner when there is more input waiting.
        vTaskDelay(pdMS_TO_TICKS(serialDevice->available() ? 1 : 10));
    }
}

void startSerialCommandsHandlerTask(bool initQueues) {
    if (initQueues) {
        cmdQueue = xQueueCreate(queueDepth, sizeof(CmdPacket));
        rspQueue = xQueueCreate(queueDepth, sizeof(bool));
    }

    xTaskCreatePinnedToCore(
        _serialCmdsTaskLoop,         // Function to implement the task
        "serialcmds",                // Name of the task (any string)
        SERIAL_CMDS_TASK_STACK_SIZE, // Stack size in bytes
        NULL, // This is a pointer to the parameter that will be passed to the new task. We are not using it
              // here and therefore it is set to NULL.
        2,    // Priority of the task
        &serialcmdsTaskHandle, // Task handle (optional, can be NULL).
#if __has_include(<ultra_ui.h>)
        tskNO_AFFINITY // 25.12.2026: core 1 belongs to the send loop, core 0 to the recording: use the free one
#elif SOC_CPU_CORES_NUM > 1
        1 // Core where the task should run. By default, all your Arduino code runs on Core 1 and the Wi-Fi
          // and RF functions
#else
        0 // Core where the task should run. ESP32-C5 has only one core
#endif
    ); // (these are usually hidden from the Arduino environment) use the Core 0.
    if (!serialcmdsTaskHandle) { Serial.println("Failed to create Serial Commands Handler task"); }
}
