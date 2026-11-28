#include "w3_u177_zero_reference.h"
#include <Preferences.h>
#include <cmath>

bool w3_u177_zero_reference_valid(const W3U177ZeroReference& ref) {
    // Exactly the historical loadEmptyZeroReference checks. Do not change the
    // calibration acceptance thresholds as part of a backup feature.
    return ref.magic==W3_ZERO_REFERENCE_MAGIC && ref.raw>0 && ref.raw<=0x00FFFFFF &&
           std::isfinite(ref.gap) && std::fabs(ref.gap)>1.0f;
}
W3ZeroRead w3_u177_read_zero_reference(W3U177ZeroReference& out) {
    out=W3U177ZeroReference{};
    Preferences prefs;
    if(!prefs.begin("w3u177z",true)) return W3ZeroRead::Unavailable;
    const size_t length=prefs.getBytesLength("zero");
    W3U177ZeroReference ref{};
    const size_t bytes=length==sizeof(ref)?prefs.getBytes("zero",&ref,sizeof(ref)):0;
    prefs.end();
    // Preferences cannot distinguish every missing-key/storage error here.
    // A zero length is deliberately NOT certified as "no calibration exists".
    if(length==0) return W3ZeroRead::AbsentOrUnreadable;
    if(length!=sizeof(ref)) return W3ZeroRead::Invalid;
    if(bytes!=sizeof(ref)) return W3ZeroRead::Unavailable;
    if(!w3_u177_zero_reference_valid(ref)) return W3ZeroRead::Invalid;
    out=ref;return W3ZeroRead::Valid;
}
const char* w3_u177_zero_read_name(W3ZeroRead s) {
    switch(s) {
        case W3ZeroRead::NotRead:return "ZERO_REFERENCE_NOT_READ";
        case W3ZeroRead::Valid:return "LOCAL_ZERO_REFERENCE_READ";
        case W3ZeroRead::Busy:return "TARE_OR_CALIBRATION_BUSY";
        case W3ZeroRead::AbsentOrUnreadable:return "ZERO_REFERENCE_ABSENT_OR_UNREADABLE";
        case W3ZeroRead::Unavailable:return "ZERO_REFERENCE_READ_UNAVAILABLE";
        case W3ZeroRead::Invalid:return "ZERO_REFERENCE_INVALID";
    }
    return "ZERO_REFERENCE_UNAVAILABLE";
}
