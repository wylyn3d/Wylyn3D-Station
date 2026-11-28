#include "w3_log.h"
#include "w3_i2c_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace w3 {
namespace {
SemaphoreHandle_t shared_i2c_mutex = nullptr;
}

bool shared_i2c_init() {
    if (shared_i2c_mutex)
        return true;

    shared_i2c_mutex = xSemaphoreCreateRecursiveMutex();
    return shared_i2c_mutex != nullptr;
}

bool shared_i2c_lock(uint32_t timeoutMs) {
    if (!shared_i2c_mutex && !shared_i2c_init())
        return false;

    TickType_t ticks = (timeoutMs == UINT32_MAX)
        ? portMAX_DELAY
        : pdMS_TO_TICKS(timeoutMs);

    return xSemaphoreTakeRecursive(shared_i2c_mutex, ticks) == pdTRUE;
}

void shared_i2c_unlock() {
    if (shared_i2c_mutex)
        xSemaphoreGiveRecursive(shared_i2c_mutex);
}


} // namespace w3
