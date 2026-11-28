#pragma once

#include <Arduino.h>

namespace w3 {

// Mutex partage du bus I2C Waveshare GPIO8/7 : tactile, ES8311 et U177.
// Toutes les transactions doivent prendre le meme verrou du debut TX
// a la fin RX. Les PN532 HSU ne passent pas par ce bus.
bool shared_i2c_init();
bool shared_i2c_lock(uint32_t timeoutMs = 1000);
void shared_i2c_unlock();

} // namespace w3
