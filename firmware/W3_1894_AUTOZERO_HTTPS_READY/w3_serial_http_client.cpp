#include "w3_serial_http_client.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {
SemaphoreHandle_t http_gate = nullptr;
}

bool w3_http_serial_init() {
    if (!http_gate) http_gate = xSemaphoreCreateRecursiveMutex();
    return http_gate != nullptr;
}

bool w3_http_serial_acquire() {
    // Avant le lancement du worker, les requetes eventuelles sont uniquement
    // sur app_task. Si la creation du mutex echoue, P2 n'active PAS le worker.
    if (!http_gate) return false;
    return xSemaphoreTakeRecursive(http_gate,portMAX_DELAY) == pdTRUE;
}

void w3_http_serial_release() {
    if (http_gate) xSemaphoreGiveRecursive(http_gate);
}
