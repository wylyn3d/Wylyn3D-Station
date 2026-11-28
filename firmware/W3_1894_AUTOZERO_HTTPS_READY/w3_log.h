#pragma once
#include <Arduino.h>
#include "wylyn3d_v03_config.h"
// Production: aucune E/S USB. Diagnostic: file bornee, jamais d'attente HMI.
#ifndef W3_DEBUG
#define W3_DEBUG 0
#endif
class W3LogSink : public Print {
public:
    using Print::write;
    size_t write(uint8_t byte) override;
    size_t write(const uint8_t* data, size_t length) override;
};
extern W3LogSink W3_LOG;
void w3_log_begin();
