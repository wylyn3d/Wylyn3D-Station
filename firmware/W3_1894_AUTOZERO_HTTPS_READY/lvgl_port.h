#pragma once

#include <stdbool.h>
#include <stdint.h>

bool lvgl_port_init(void);
bool lvgl_port_deinit(void);
bool lvgl_port_lock(int timeout_ms);
bool lvgl_port_unlock(void);
void lvgl_port_backlight(bool on);
bool lvgl_port_backlight_is_on(void);
uint32_t lvgl_port_last_touch_ms(void);
