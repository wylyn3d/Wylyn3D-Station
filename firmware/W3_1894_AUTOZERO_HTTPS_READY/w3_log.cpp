#include "w3_log.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
W3LogSink W3_LOG;
#if W3_DEBUG
static QueueHandle_t log_queue = nullptr;
static void log_task(void*) {
    uint8_t data[128];
    for (;;) {
        if (xQueueReceive(log_queue, data, portMAX_DELAY) != pdTRUE) continue;
        size_t length = 1;
        while (length < sizeof(data) && xQueueReceive(log_queue, data + length, 0) == pdTRUE) ++length;
        // Seule cette tache basse priorite touche USB. Elle peut attendre
        // le PC sans retenir le mutex LVGL ni la boucle applicative.
        if (Serial) Serial.write(data, length);
    }
}
#endif
void w3_log_begin() {
#if W3_DEBUG
    if (log_queue) return;
    log_queue = xQueueCreate(1024, sizeof(uint8_t));
    if (log_queue && xTaskCreate(log_task, "w3_log", 2048, nullptr, 1, nullptr) != pdPASS) {
        vQueueDelete(log_queue); log_queue = nullptr;
    }
#endif
}
size_t W3LogSink::write(uint8_t byte) { return write(&byte, 1); }
size_t W3LogSink::write(const uint8_t* data, size_t length) {
#if W3_DEBUG
    if (log_queue) {
        for (size_t i = 0; i < length; ++i)
            if (xQueueSend(log_queue, data + i, 0) != pdTRUE) break;
    }
#else
    (void)data;
#endif
    return length; // diagnostic perdu si plein, jamais de backpressure
}
