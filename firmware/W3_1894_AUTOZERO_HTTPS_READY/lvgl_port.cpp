#include "w3_log.h"
#include "lvgl_port.h"

#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include <Arduino_GFX_Library.h>
#include <TCA9554.h>
#include "esp_lcd_touch_axs15231b.h"
#include "w3_i2c_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

namespace {

constexpr int LCD_QSPI_CS = 12;
constexpr int LCD_QSPI_CLK = 5;
constexpr int LCD_QSPI_D0 = 1;
constexpr int LCD_QSPI_D1 = 2;
constexpr int LCD_QSPI_D2 = 3;
constexpr int LCD_QSPI_D3 = 4;
constexpr int LCD_BACKLIGHT = 6;
constexpr int I2C_SDA = 8;
constexpr int I2C_SCL = 7;

// Native AXS15231B panel geometry.
constexpr int LCD_WIDTH = 320;
constexpr int LCD_HEIGHT = 480;

// Application geometry. LVGL stays native landscape; only the final flush is
// rotated to the portrait-native controller coordinates.
constexpr int UI_WIDTH = 480;
constexpr int UI_HEIGHT = 320;

TCA9554 tca(0x20);
Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    LCD_QSPI_CS, LCD_QSPI_CLK,
    LCD_QSPI_D0, LCD_QSPI_D1,
    LCD_QSPI_D2, LCD_QSPI_D3
);
Arduino_AXS15231B *gfx = new Arduino_AXS15231B(
    bus, -1 /* RST */, 0 /* native panel rotation */, false,
    LCD_WIDTH, LCD_HEIGHT
);

SemaphoreHandle_t lvgl_mux = nullptr;
TaskHandle_t lvgl_task_handle = nullptr;
static volatile bool screen_light_on = true;
static volatile uint32_t touch_last_ms = 0;
static bool consume_wake_until_released = false;
lv_color_t *draw_buf_1 = nullptr;
lv_color_t *draw_buf_2 = nullptr;
uint16_t *rotated_buf = nullptr;
lv_display_t *display = nullptr;

uint32_t millis_cb() { return millis(); }

// Logical landscape (x,y) -> native panel portrait:
// panel_x = 319 - y, panel_y = x.
// This is the same orientation used by the validated 800x480 reference.
void flush_callback(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    // The panel is physically 320x480, while the application is designed
    // natively at 480x320 landscape.  Use the same proven full-frame transfer
    // path as the validated reference project: rotate the complete LVGL frame
    // in PSRAM, then send it with Arduino_GFX's draw16bitRGBBitmap().
    //
    // IMPORTANT: LVGL is deliberately configured in FULL render mode here.
    // Partial flushes cannot be mapped to a rotated AXS15231B window reliably
    // with this Arduino_GFX driver.  At 480x320 this is only 153,600 pixels,
    // versus 384,000 pixels in the old 800x480 UI, so the expensive operation
    // is substantially smaller than in the previous working reference.
    (void)area;

    const uint16_t *src = reinterpret_cast<const uint16_t *>(px_map);

    // Logical landscape -> native portrait orientation:
    // panel_x = 319 - logical_y
    // panel_y = logical_x
    for (int panel_y = 0; panel_y < LCD_HEIGHT; ++panel_y) {
        for (int panel_x = 0; panel_x < LCD_WIDTH; ++panel_x) {
            const int logical_x = panel_y;
            const int logical_y = LCD_WIDTH - 1 - panel_x;
            rotated_buf[panel_y * LCD_WIDTH + panel_x] =
                src[logical_y * UI_WIDTH + logical_x];
        }
    }

    gfx->draw16bitRGBBitmap(0, 0, rotated_buf, LCD_WIDTH, LCD_HEIGHT);
    lv_display_flush_ready(disp);
}

void touch_read(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    touch_data_t touch_data;

    if (!w3::shared_i2c_lock(20)) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    bsp_touch_read();
    w3::shared_i2c_unlock();

    if (bsp_touch_get_coordinates(&touch_data)) {
        touch_last_ms = millis();
        if (!screen_light_on) {
            digitalWrite(LCD_BACKLIGHT, HIGH);
            screen_light_on = true;
            consume_wake_until_released = true;
        }
        // Never execute the control touched to wake the dark display.
        if (consume_wake_until_released) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }
        const int panel_x = touch_data.coords[0].x;
        const int panel_y = touch_data.coords[0].y;
        const int logical_x = panel_y;
        const int logical_y = LCD_WIDTH - 1 - panel_x;

        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x =
            logical_x < 0 ? 0 :
            (logical_x >= UI_WIDTH ? UI_WIDTH - 1 : logical_x);

        data->point.y =
            logical_y < 0 ? 0 :
            (logical_y >= UI_HEIGHT ? UI_HEIGHT - 1 : logical_y);
    } else {
        consume_wake_until_released = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void lvgl_task(void *arg) {
    (void)arg;
    while (true) {
        if (lvgl_port_lock(-1)) {
            uint32_t delay_ms = lv_timer_handler();
            lvgl_port_unlock();
            if (delay_ms < 5) delay_ms = 5;
            if (delay_ms > 20) delay_ms = 20;
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

} // namespace

bool lvgl_port_init(void) {
    W3_LOG.println("[W3 HMI] Initializing native Waveshare 3.5B display stack (480x320 LVGL)");

    if (!w3::shared_i2c_init()) {
        W3_LOG.println("[W3 HMI] ERROR: shared I2C mutex creation failed");
        return false;
    }

    Wire.begin(I2C_SDA, I2C_SCL, 400000);

    // TCA9554 EXIO1 controls the LCD reset on the 3.5B.
    tca.begin();
    tca.pinMode1(1, OUTPUT);
    tca.write1(1, 1);
    delay(10);
    tca.write1(1, 0);
    delay(10);
    tca.write1(1, 1);
    delay(200);

    bsp_touch_init(&Wire, -1, 0, LCD_WIDTH, LCD_HEIGHT);

    if (!gfx->begin()) {
        W3_LOG.println("[W3 HMI] ERROR: gfx->begin() failed");
        return false;
    }

    gfx->fillScreen(RGB565_BLACK);
    pinMode(LCD_BACKLIGHT, OUTPUT);
    digitalWrite(LCD_BACKLIGHT, HIGH);
    screen_light_on = true;
    touch_last_ms = millis();

    lv_init();
    lv_tick_set_cb(millis_cb);

    const size_t lvgl_buffer_bytes =
        static_cast<size_t>(UI_WIDTH) * UI_HEIGHT * sizeof(lv_color_t);
    const size_t rotated_buffer_bytes =
        static_cast<size_t>(LCD_WIDTH) * LCD_HEIGHT * sizeof(uint16_t);

    draw_buf_1 = static_cast<lv_color_t *>(
        heap_caps_malloc(lvgl_buffer_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );
    draw_buf_2 = static_cast<lv_color_t *>(
        heap_caps_malloc(lvgl_buffer_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );
    rotated_buf = static_cast<uint16_t *>(
        heap_caps_malloc(rotated_buffer_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );

    if (!draw_buf_1 || !draw_buf_2 || !rotated_buf) {
        W3_LOG.println("[W3 HMI] ERROR: LVGL buffer allocation failed");
        return false;
    }

    display = lv_display_create(UI_WIDTH, UI_HEIGHT);
    if (!display) {
        W3_LOG.println("[W3 HMI] ERROR: lv_display_create failed");
        return false;
    }

    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush_callback);
    lv_display_set_buffers(
        display,
        draw_buf_1,
        draw_buf_2,
        lvgl_buffer_bytes,
        LV_DISPLAY_RENDER_MODE_FULL
    );
    lv_display_set_default(display);

    lv_indev_t *indev = lv_indev_create();
    if (!indev) {
        W3_LOG.println("[W3 HMI] ERROR: lv_indev_create failed");
        return false;
    }
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read);

    lvgl_mux = xSemaphoreCreateRecursiveMutex();
    if (!lvgl_mux) {
        W3_LOG.println("[W3 HMI] ERROR: LVGL mutex creation failed");
        return false;
    }

    const BaseType_t result = xTaskCreatePinnedToCore(
        lvgl_task, "lvgl", 8192, nullptr, 2, &lvgl_task_handle, 1
    );
    if (result != pdPASS) {
        W3_LOG.println("[W3 HMI] ERROR: LVGL task creation failed");
        return false;
    }

    W3_LOG.println("[W3 HMI] Native Waveshare 3.5B stack ready: LVGL 480x320 full render");
    return true;
}

bool lvgl_port_lock(int timeout_ms) {
    if (!lvgl_mux) return false;
    if (timeout_ms < 0) return xSemaphoreTakeRecursive(lvgl_mux, portMAX_DELAY) == pdTRUE;
    return xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

bool lvgl_port_unlock(void) {
    if (lvgl_mux) return xSemaphoreGiveRecursive(lvgl_mux) == pdTRUE;
    return false;
}

bool lvgl_port_deinit(void) {
    return true;
}

void lvgl_port_backlight(bool on) {
    digitalWrite(6, on ? HIGH : LOW);
    screen_light_on = on;
}
bool lvgl_port_backlight_is_on(void) { return screen_light_on; }
uint32_t lvgl_port_last_touch_ms(void) { return touch_last_ms; }
