#pragma once
#include <cstdint>

// Existing P26F w3u177z/zero ABI. This is the local empty-plate reference,
// NOT a complete image of U177 registers or a full calibration certificate.
constexpr uint32_t W3_ZERO_REFERENCE_MAGIC=0x57335A31UL;
struct W3U177ZeroReference {
    uint32_t magic=0;
    int32_t raw=0;
    float gap=0;
};
static_assert(sizeof(W3U177ZeroReference)==12,"Existing zero reference ABI");
enum class W3ZeroRead { NotRead, Valid, Busy, AbsentOrUnreadable, Unavailable, Invalid };
bool w3_u177_zero_reference_valid(const W3U177ZeroReference&);
// Logical Preferences read on an ALREADY booted system. Fixed namespace/key,
// read-only open; no init, writes, hardware command or raw partition API.
// Backup caller must own app_task and exclude the calibration writer.
W3ZeroRead w3_u177_read_zero_reference(W3U177ZeroReference&);
const char* w3_u177_zero_read_name(W3ZeroRead);
