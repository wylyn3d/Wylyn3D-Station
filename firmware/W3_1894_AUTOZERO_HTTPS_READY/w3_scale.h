#pragma once

#include <Arduino.h>

namespace w3 {

struct ScaleState {
    bool online = false;
    bool valid = false;
    bool tare_ok = false;
    bool cal_ok = false;
    bool stable = false;
    bool fault = false;
    int raw = 0;
    int fault_count = 0;
    float weight_g = 0.0f;
    float instant_g = 0.0f;
    float range_g = 0.0f;
    String message;
};

class Scale {
public:
    void begin();
    void service();
    void requestTare();

    void setSimulatedWeight(float weight_g, bool stable = true);
    bool isSimulated() const;

    const ScaleState& state() const { return state_; }
    bool online() const { return state_.online; }
    bool consumeChanged();
    const char* backendName() const;

private:
    void markChanged();

    ScaleState state_;
    bool changed_ = true;
};

} // namespace w3
