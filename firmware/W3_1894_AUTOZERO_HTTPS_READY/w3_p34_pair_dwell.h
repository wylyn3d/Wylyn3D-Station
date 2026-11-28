#pragma once
#include <stdint.h>

// P34: observe stable physical UID identity without interpreting a missed
// multiplexed RF scan as a removal. READ-ONLY identification only.
// A successful observation never authorizes an NFC write, calibration or
// stock action; the caller must still require a fresh simultaneous pair.
template <typename PairKey>
inline bool w3_p34_pair_dwell_update(
    const PairKey& visible_pair, bool visible_side_mismatch,
    PairKey& remembered_pair, uint32_t& first_ms,
    uint32_t& last_seen_ms, uint32_t now,
    uint32_t dwell_ms, uint32_t missing_grace_ms) {
    if (visible_side_mismatch) {
        remembered_pair=PairKey(); first_ms=0; last_seen_ms=0;
    }
    if (!visible_pair.length()) {
        if (remembered_pair.length() &&
            (uint32_t)(now-last_seen_ms)>missing_grace_ms) {
            remembered_pair=PairKey(); first_ms=0; last_seen_ms=0;
        }
        return false;
    }
    if (visible_pair!=remembered_pair || !first_ms) {
        remembered_pair=visible_pair;
        first_ms=now;
    }
    last_seen_ms=now;
    return (uint32_t)(now-first_ms)>=dwell_ms;
}

// Pure predicate for a narrow, bounded HOME TLS retention window.
// The real firmware separately checks verified origin, physical unload,
// absence of NFC/stock work, and does not initiate any new connection.
inline bool w3_p34_unload_continuity(bool home, bool session_latched,
    bool platform_empty, bool no_work, bool verified_socket,
    uint32_t hold_age_ms, uint32_t hold_limit_ms) {
    return home && session_latched && platform_empty && no_work &&
           verified_socket && hold_age_ms<=hold_limit_ms;
}
