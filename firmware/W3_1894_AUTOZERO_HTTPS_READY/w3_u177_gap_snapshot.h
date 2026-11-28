#pragma once
#include <cstdint>
#include <cmath>

// Last GAP value already read by the normal driver in this boot. Not a new
// acquisition, full peripheral image, certificate, UTC time or restore command.
struct W3U177GapObservation {
    bool known=false;
    float gap=0;
    uint32_t observed_ms=0;
};
inline bool w3_u177_gap_observation_valid(const W3U177GapObservation& v) {
    return v.known && std::isfinite(v.gap) && std::fabs(v.gap)>1.0f && std::fabs(v.gap)<=100000.0f;
}
class W3U177GapCache {
public:
    void invalidate() {value_=W3U177GapObservation{};}
    void observe(float gap,uint32_t ms) {
        value_={true,gap,ms};
        if(!w3_u177_gap_observation_valid(value_)) invalidate();
    }
    void copy(W3U177GapObservation& out,bool driver_qualified) const {
        out=driver_qualified?value_:W3U177GapObservation{};
    }
private:
    W3U177GapObservation value_{};
};
