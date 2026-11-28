#pragma once
// Wylyn3D W3SETUP/2: local USB first-time Wi-Fi provisioning *transport*.
// Standalone, fixed-memory C++11; NOT a target-qualified firmware.
// Caller MUST enforce physical USB, no previous Wi-Fi NVS, no active NFC and
// must store credentials ONLY after WL_CONNECTED in the existing Wi-Fi service.
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

namespace w3setup {
static constexpr uint32_t SESSION_MS = 60000U;
static constexpr size_t MAX_LINE = 190U;
static constexpr size_t SSID_BYTES = 32U;
static constexpr size_t PASS_BYTES = 63U;

enum class Status { Invalid, Refused, Ready, Expired, Cancelled, Connecting };
struct Result {
    Status status = Status::Invalid;
    bool connect = false;
    char ssid[SSID_BYTES + 1] = {};
    char password[PASS_BYTES + 1] = {};
    // No lifetime guarantee on credentials beyond immediate processing.
};
inline void wipe(void* data, size_t len) {
    volatile unsigned char* dst = static_cast<volatile unsigned char*>(data);
    while (len--) *dst++ = 0;
}
inline int digit(char c) {
    if (c >= 'A' && c <= 'Z') return c-'A';
    if (c >= 'a' && c <= 'z') return c-'a'+26;
    if (c >= '0' && c <= '9') return c-'0'+52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}
// Canonical unpadded base64url, with complete end-padding-bit check.
inline bool decode(const char* in, char* out, size_t capacity, size_t* written) {
    if (!in || !out || capacity == 0 || !written) return false;
    const size_t n = strlen(in);
    if (!n || n > 84 || n % 4 == 1) return false;
    unsigned value = 0, bits = 0;
    size_t used = 0;
    for (size_t i = 0; i < n; ++i) {
        const int d = digit(in[i]);
        if (d < 0) return false;
        value = (value << 6) | static_cast<unsigned>(d);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (used >= capacity - 1) return false;
            const unsigned char byte = static_cast<unsigned char>((value >> bits) & 0xffU);
            if (byte == 0) return false;  // forbid embedded C-string terminators
            out[used++] = static_cast<char>(byte);
        }
        value &= (1U << bits) - 1;
    }
    if (value != 0) return false; // non-canonical residual bits
    out[used] = '\0';
    *written = used;
    return true;
}
inline bool password_ok(const char* password, size_t n) {
    if (n == 0) return true; // explicitly open AP, encoded as '-' on the wire
    if (n < 8 || n > PASS_BYTES) return false;
    for (size_t i=0;i<n;++i) if (password[i] < 0x20 || password[i] > 0x7e) return false;
    return true;
}
class Session {
    char nonce_[17] = {};
    uint32_t since_ = 0;
    bool active_ = false;
public:
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() { clear(); }
    void clear() { wipe(nonce_, sizeof nonce_); active_ = false; since_ = 0; }
    bool active() const { return active_; }
    // Caller obtains unpredictable 64-bit random from ESP RNG, not millis().
    Result begin(uint32_t now, uint64_t entropy, bool first_setup_allowed, char nonce_out[17]) {
        clear();
        Result result;
        result.status = Status::Refused;
        if (!first_setup_allowed || entropy == 0 || !nonce_out) return result;
        snprintf(nonce_, sizeof nonce_, "%08x%08x",
                 static_cast<unsigned>(entropy >> 32), static_cast<unsigned>(entropy));
        memcpy(nonce_out, nonce_, sizeof nonce_);
        since_ = now;
        active_ = true;
        result.status = Status::Ready;
        return result;
    }
    Result cancel(uint32_t now, const char* nonce) {
        Result r;
        r.status = Status::Refused;
        if (!active_) return r;
        if (static_cast<uint32_t>(now-since_) > SESSION_MS) {
            clear();r.status = Status::Expired;return r;
        }
        if (nonce_match(nonce)) { clear();r.status = Status::Cancelled; }
        return r;
    }
    Result set(uint32_t now, const char* nonce, const char* encoded_ssid,
               const char* encoded_password, bool first_setup_allowed) {
        Result r;
        r.status = Status::Refused;
        if (!active_) return r;
        if (static_cast<uint32_t>(now-since_) > SESSION_MS) {
            clear();r.status = Status::Expired;return r;
        }
        if (!nonce_match(nonce) || !first_setup_allowed) { clear();return r; }
        // One attempt per nonce; invalid frames may not be retried without begin.
        clear();
        r.status = Status::Invalid;
        size_t ssidlen = 0, passlen = 0;
        if (!decode(encoded_ssid, r.ssid, sizeof r.ssid, &ssidlen) ||
            ssidlen == 0 || ssidlen > SSID_BYTES) {
            wipe(r.ssid, sizeof r.ssid);return r;
        }
        if (encoded_password && !strcmp(encoded_password,"-")) {
            r.password[0] = '\0';
            passlen = 0;
        } else if (!decode(encoded_password, r.password, sizeof r.password, &passlen)) {
            wipe(r.ssid, sizeof r.ssid);return r;
        }
        if (!password_ok(r.password,passlen)) {
            wipe(r.ssid, sizeof r.ssid);wipe(r.password, sizeof r.password);return r;
        }
        r.status = Status::Connecting;
        r.connect = true;
        return r;
    }
private:
    bool nonce_match(const char* given) const {
        if (!given || strlen(given) != 16) return false;
        unsigned char diff = 0;
        for (size_t i=0;i<16;++i) diff |= static_cast<unsigned char>(nonce_[i] ^ given[i]);
        return diff == 0;
    }
};
// Strict zero-allocation tokenizer. Modifies only a *temporary* line copy.
// Caller MUST wipe the copy after use; never echo tokens into serial logs.
inline bool tokens(char* line, char* out[6], size_t& count) {
    count=0;
    if (!line || strlen(line)>MAX_LINE) return false;
    char* p=line;
    while (*p) {
        if (count == 6) return false;
        char* q=strchr(p,' ');
        if (q == p) return false;
        out[count++]=p;
        if (!q) break;
        *q='\0';
        p=q+1;
        if (!*p || *p==' ') return false;
    }
    return count != 0;
}
} // namespace w3setup
