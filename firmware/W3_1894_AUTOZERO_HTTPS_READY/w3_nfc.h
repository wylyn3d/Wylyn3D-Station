#pragma once

#include <Arduino.h>

namespace w3 {

enum class Ntag21xKind : uint8_t {
    UNKNOWN = 0,
    NTAG213,
    NTAG215,
    NTAG216,
    OTHER
};

const char* ntag21xKindName(Ntag21xKind kind);
size_t ntag21xUserBytes(Ntag21xKind kind);
uint8_t ntag21xUserLastPage(Ntag21xKind kind);

struct NfcTag {
    bool present = false;
    uint8_t uid[10] = {};
    uint8_t uidLength = 0;
    uint8_t sensRes[2] = {};
    uint8_t selRes = 0;

    void clear();
};

class Nfc;

// PN532 HSU/UART reader.
// The transport has been validated on the real Waveshare ESP32-S3-Touch-LCD-3.5B
// with both hardware UART pin pairs used by Wylyn3D.
class NfcHsuReader {
    friend class Nfc;
public:
    NfcHsuReader(HardwareSerial& serial, int rxPin, int txPin, const char* name);

    bool begin();
    void update();

    bool online() const { return online_; }
    const NfcTag& tag() const { return tag_; }

    // Clears only the cached physical presence state. It does not reset,
    // reconfigure or power-cycle the PN532.
    void clearTagState() { tag_.clear(); }

    bool writeUserPages(uint8_t startPage, const uint8_t* data, size_t length);
    bool readUserPages(uint8_t startPage, uint8_t* data, size_t length);
    bool verifyUserPages(uint8_t startPage, const uint8_t* data, size_t length);

    // Efface uniquement la zone utilisateur d'un NTAG213/215/216.
    // UID, Capability Container, lock bytes et configuration ne sont pas ecrits.
    bool eraseNtag21xUserMemory();

    Ntag21xKind identifyNtag21x();

    // Read-only MIFARE Classic helper used by the universal tag probe.
    // Authentication uses Key A supplied by the Bridge; this function never
    // writes a MIFARE block.
    bool readMifareClassicBlock(uint8_t block, const uint8_t keyA[6], uint8_t out[16]);

private:
    static constexpr uint32_t HSU_BAUD = 115200;

    HardwareSerial& serial_;
    int rxPin_;
    int txPin_;
    const char* name_;
    bool online_ = false;
    NfcTag tag_;
    Nfc* controller_ = nullptr;
    // Known-off is mandatory before another antenna may transmit.
    bool rfKnown_ = false;
    bool rfOn_ = false;
    bool needsReselect_ = true;

    bool setRfField(bool enabled);
    bool ensureTagSelected();

    void flushRx();
    bool readByte(uint8_t& out, uint32_t deadline);
    bool readAck(uint32_t timeoutMs);
    bool readResponse(uint8_t expectedResponseCmd,
                      uint8_t* out, size_t outCap, size_t& outLen,
                      uint32_t timeoutMs);
    bool sendCommand(uint8_t command,
                     const uint8_t* params, size_t paramsLen,
                     uint8_t* out, size_t outCap, size_t& outLen,
                     uint32_t timeoutMs, bool wake = false);
    bool detectTarget();
    void setTag(const uint8_t* uid, uint8_t uidLength,
                const uint8_t sensRes[2], uint8_t selRes);
    bool inDataExchange(const uint8_t* data, size_t dataLen,
                        uint8_t* out, size_t outCap, size_t& outLen,
                        uint32_t timeoutMs);
    bool inCommunicateThru(const uint8_t* data, size_t dataLen,
                           uint8_t* out, size_t outCap, size_t& outLen,
                           uint32_t timeoutMs);
    bool writeType2Page(uint8_t page, const uint8_t data[4]);
    bool readType2Block(uint8_t startPage, uint8_t out[16]);
    bool reselectSameTarget(const uint8_t* expectedUid, uint8_t expectedUidLength);
};

class Nfc {
    friend class NfcHsuReader;
public:
    bool begin();
    void update();
    // A failed RF OFF/ON command latches a fault until reboot.
    bool rfHealthy() const { return !rfFault_; }

    NfcHsuReader& left() { return left_; }
    NfcHsuReader& right() { return right_; }
    const NfcHsuReader& left() const { return left_; }
    const NfcHsuReader& right() const { return right_; }

private:
    bool acquire(NfcHsuReader& requested);
    void latchRfFault(const char* reason);
    NfcHsuReader* rfOwner_ = nullptr;
    bool rfFault_ = true; // fail closed before begin()
    uint32_t rfSwitchCount_ = 0;
    uint32_t lastRfReportMs_ = 0;

    // Logical LEFT keeps the already validated UART.
    NfcHsuReader left_{Serial1, 47, 48, "LEFT"};

    // Logical RIGHT uses the second validated hardware UART.
    NfcHsuReader right_{Serial2, 41, 18, "RIGHT"};

    // Keep the foreground application responsive: only one PN532 scan is
    // launched at a time and the two hardware UART readers are alternated.
    uint32_t lastScanMs_ = 0;
    bool scanLeftNext_ = true;
};

} // namespace w3
