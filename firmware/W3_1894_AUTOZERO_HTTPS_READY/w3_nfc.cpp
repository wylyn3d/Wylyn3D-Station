#include "w3_log.h"
#include "w3_nfc.h"

namespace w3 {

namespace {
constexpr uint8_t PN532_PN532_TO_HOST = 0xD5;
constexpr uint8_t PN532_COMMAND_GET_FIRMWARE = 0x02;
constexpr uint8_t PN532_COMMAND_SAM_CONFIGURATION = 0x14;
constexpr uint8_t PN532_COMMAND_RF_CONFIGURATION = 0x32;
// PN532 UM0701-02 sec 7.3.1: CfgItem=0x01, bit0 RF ON/OFF.
// AutoRFCA=0: make the field deterministic and verify OFF before peer ON.
constexpr uint8_t PN532_RF_FIELD = 0x01;
constexpr uint8_t PN532_COMMAND_IN_LIST_PASSIVE_TARGET = 0x4A;
constexpr uint8_t PN532_COMMAND_IN_DATA_EXCHANGE = 0x40;
constexpr uint8_t PN532_COMMAND_IN_COMMUNICATE_THRU = 0x42;

constexpr uint8_t TYPE2_READ = 0x30;
constexpr uint8_t TYPE2_WRITE = 0xA2;
constexpr uint8_t TYPE2_GET_VERSION = 0x60;
constexpr uint8_t MIFARE_CLASSIC_AUTH_A = 0x60;
constexpr uint8_t MIFARE_CLASSIC_READ = 0x30;
constexpr uint8_t NTAG_USER_FIRST_PAGE = 4;
constexpr uint8_t NTAG213_USER_LAST_PAGE = 39;
constexpr uint8_t NTAG215_USER_LAST_PAGE = 129;
constexpr uint8_t NTAG216_USER_LAST_PAGE = 225;
}

const char* ntag21xKindName(Ntag21xKind kind) {
    switch (kind) {
        case Ntag21xKind::NTAG213: return "NTAG213";
        case Ntag21xKind::NTAG215: return "NTAG215";
        case Ntag21xKind::NTAG216: return "NTAG216";
        case Ntag21xKind::OTHER: return "OTHER";
        default: return "UNKNOWN";
    }
}

size_t ntag21xUserBytes(Ntag21xKind kind) {
    switch (kind) {
        case Ntag21xKind::NTAG213: return 144;
        case Ntag21xKind::NTAG215: return 504;
        case Ntag21xKind::NTAG216: return 888;
        default: return 0;
    }
}

uint8_t ntag21xUserLastPage(Ntag21xKind kind) {
    switch (kind) {
        case Ntag21xKind::NTAG213: return NTAG213_USER_LAST_PAGE;
        case Ntag21xKind::NTAG215: return NTAG215_USER_LAST_PAGE;
        case Ntag21xKind::NTAG216: return NTAG216_USER_LAST_PAGE;
        default: return 0;
    }
}

void NfcTag::clear() {
    present = false;
    uidLength = 0;
    memset(uid, 0, sizeof(uid));
    memset(sensRes, 0, sizeof(sensRes));
    selRes = 0;
}

// -----------------------------------------------------------------------------
// DUAL PN532 - HSU/UART transport
// LEFT : Serial1 RX=47 TX=48
// RIGHT: Serial2 RX=41 TX=18
// Both pin pairs passed the same isolated 120 READ + 80 WRITE/VERIFY + restore
// stress test before integration here.
// -----------------------------------------------------------------------------

NfcHsuReader::NfcHsuReader(HardwareSerial& serial, int rxPin, int txPin, const char* name)
    : serial_(serial), rxPin_(rxPin), txPin_(txPin), name_(name) {}

void NfcHsuReader::flushRx() {
    while (serial_.available()) {
        serial_.read();
    }
}

bool NfcHsuReader::readByte(uint8_t& out, uint32_t deadline) {
    while ((int32_t)(deadline - millis()) > 0) {
        const int v = serial_.read();
        if (v >= 0) {
            out = static_cast<uint8_t>(v);
            return true;
        }
        delay(1);
    }
    return false;
}

bool NfcHsuReader::readAck(uint32_t timeoutMs) {
    static const uint8_t ack[] = {0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00};
    uint8_t matched = 0;
    const uint32_t deadline = millis() + timeoutMs;

    while ((int32_t)(deadline - millis()) > 0) {
        const int v = serial_.read();
        if (v < 0) {
            delay(1);
            continue;
        }
        const uint8_t b = static_cast<uint8_t>(v);
        if (b == ack[matched]) {
            ++matched;
            if (matched == sizeof(ack)) {
                return true;
            }
        } else {
            matched = (b == ack[0]) ? 1 : 0;
        }
    }
    return false;
}

bool NfcHsuReader::readResponse(uint8_t expectedResponseCmd,
                                uint8_t* out, size_t outCap, size_t& outLen,
                                uint32_t timeoutMs) {
    outLen = 0;
    const uint32_t deadline = millis() + timeoutMs;

    // Find 00 00 FF without assuming byte alignment after wake-up.
    uint8_t state = 0;
    bool preambleFound = false;
    while ((int32_t)(deadline - millis()) > 0) {
        const int v = serial_.read();
        if (v < 0) {
            delay(1);
            continue;
        }
        const uint8_t b = static_cast<uint8_t>(v);
        if (state == 0) {
            state = (b == 0x00) ? 1 : 0;
        } else if (state == 1) {
            state = (b == 0x00) ? 2 : 0;
        } else {
            if (b == 0xFF) {
                preambleFound = true;
                break;
            }
            state = (b == 0x00) ? 2 : 0;
        }
    }
    if (!preambleFound) {
        return false;
    }

    uint8_t len = 0;
    uint8_t lcs = 0;
    if (!readByte(len, deadline) || !readByte(lcs, deadline)) {
        return false;
    }
    if (static_cast<uint8_t>(len + lcs) != 0 || len < 2 || len > 64) {
        return false;
    }

    uint8_t data[64] = {};
    uint8_t sum = 0;
    for (uint8_t i = 0; i < len; ++i) {
        if (!readByte(data[i], deadline)) {
            return false;
        }
        sum = static_cast<uint8_t>(sum + data[i]);
    }

    uint8_t dcs = 0;
    uint8_t post = 0;
    if (!readByte(dcs, deadline) || !readByte(post, deadline)) {
        return false;
    }
    if (static_cast<uint8_t>(sum + dcs) != 0 || post != 0x00) {
        return false;
    }
    if (data[0] != PN532_PN532_TO_HOST || data[1] != expectedResponseCmd) {
        return false;
    }

    const size_t payloadLen = static_cast<size_t>(len) - 2;
    if (payloadLen > outCap || (payloadLen > 0 && !out)) {
        return false;
    }
    if (payloadLen > 0) {
        memcpy(out, &data[2], payloadLen);
    }
    outLen = payloadLen;
    return true;
}

bool NfcHsuReader::sendCommand(uint8_t command,
                               const uint8_t* params, size_t paramsLen,
                               uint8_t* out, size_t outCap, size_t& outLen,
                               uint32_t timeoutMs, bool wake) {
    outLen = 0;
    if (paramsLen > 48 || (paramsLen > 0 && !params)) {
        return false;
    }

    uint8_t frame[64] = {};
    const uint8_t dataLen = static_cast<uint8_t>(paramsLen + 2); // D4 + CMD + params
    size_t p = 0;
    frame[p++] = 0x00;
    frame[p++] = 0x00;
    frame[p++] = 0xFF;
    frame[p++] = dataLen;
    frame[p++] = static_cast<uint8_t>(0x100 - dataLen);
    frame[p++] = 0xD4;
    frame[p++] = command;

    uint8_t sum = static_cast<uint8_t>(0xD4 + command);
    for (size_t i = 0; i < paramsLen; ++i) {
        frame[p++] = params[i];
        sum = static_cast<uint8_t>(sum + params[i]);
    }
    frame[p++] = static_cast<uint8_t>(0x100 - sum);
    frame[p++] = 0x00;

    flushRx();

    if (wake) {
        // Validated HSU wake sequence: 55 55 + 12 x 00 followed immediately
        // by the first PN532 frame in the same UART write.
        uint8_t wire[80] = {};
        size_t w = 0;
        wire[w++] = 0x55;
        wire[w++] = 0x55;
        for (uint8_t i = 0; i < 12; ++i) {
            wire[w++] = 0x00;
        }
        memcpy(&wire[w], frame, p);
        w += p;
        if (serial_.write(wire, w) != w) {
            return false;
        }
    } else if (serial_.write(frame, p) != p) {
        return false;
    }

    serial_.flush();

    if (!readAck(timeoutMs)) {
        return false;
    }
    return readResponse(static_cast<uint8_t>(command + 1), out, outCap, outLen, timeoutMs);
}

bool NfcHsuReader::begin() {
    tag_.clear();
    online_ = false;

    serial_.end();
    delay(30);
    serial_.begin(HSU_BAUD, SERIAL_8N1, rxPin_, txPin_);
    delay(80);
    flushRx();

    uint8_t firmware[4] = {};
    size_t firmwareLen = 0;
    if (!sendCommand(PN532_COMMAND_GET_FIRMWARE, nullptr, 0,
                     firmware, sizeof(firmware), firmwareLen, 1000, true) ||
        firmwareLen != sizeof(firmware)) {
        W3_LOG.printf("[W3 NFC] %s HSU: PN532 absent RX=%d TX=%d\n", name_, rxPin_, txPin_);
        return false;
    }

    const uint8_t sam[3] = {0x01, 0x14, 0x01};
    size_t samLen = 0;
    if (!sendCommand(PN532_COMMAND_SAM_CONFIGURATION, sam, sizeof(sam),
                     nullptr, 0, samLen, 800, true) || samLen != 0) {
        W3_LOG.printf("[W3 NFC] %s HSU: SAMConfiguration failed\n", name_);
        return false;
    }

    online_ = true;
    // FIX-N-RF1: immediately disable EACH antenna after SAM init.
    // If OFF is unconfirmed, abort rather than let two readers emit together.
    if (!setRfField(false)) {
        online_ = false;
        W3_LOG.printf("[W3 NFC-RF] %s INIT RF OFF FAILED (fail-closed)\n", name_);
        return false;
    }
    W3_LOG.printf(
        "[W3 NFC] %s HSU firmware IC=0x%02X Ver=%u.%u Support=0x%02X RF=OFF\n",
        name_, firmware[0], firmware[1], firmware[2], firmware[3]
    );
    return true;
}

bool NfcHsuReader::setRfField(bool enabled) {
    const uint8_t params[2] = {PN532_RF_FIELD, static_cast<uint8_t>(enabled ? 0x01 : 0x00)};
    size_t responseLength = 0;
    // Response to RFConfiguration is D5 33 with zero payload.
    const bool ok = sendCommand(PN532_COMMAND_RF_CONFIGURATION,
                                params, sizeof(params), nullptr, 0,
                                responseLength, 500, true) && responseLength == 0;
    if (!ok) {
        rfKnown_ = false;
        W3_LOG.printf("[W3 NFC-RF] %s RF %s ACK FAILED\n",
                      name_, enabled ? "ON" : "OFF");
        return false;
    }
    rfKnown_ = true;
    rfOn_ = enabled;
    needsReselect_ = true; // target may be invalid after any RF transition
    return true;
}

bool NfcHsuReader::ensureTagSelected() {
    if (!online_ || !tag_.present || !controller_ ||
        !controller_->acquire(*this)) {
        return false;
    }
    if (!needsReselect_)
        return true;

    // Never use a stale Tg=1 after another antenna was selected.
    uint8_t expectedUid[sizeof(tag_.uid)] = {};
    const uint8_t expectedLength = tag_.uidLength;
    if (!expectedLength || expectedLength > sizeof(expectedUid))
        return false;
    memcpy(expectedUid, tag_.uid, expectedLength);
    if (!reselectSameTarget(expectedUid, expectedLength)) {
        tag_.clear();
        W3_LOG.printf("[W3 NFC-RF] %s UID reselect failed after RF switch\n", name_);
        return false;
    }
    needsReselect_ = false;
    return true;
}

void NfcHsuReader::setTag(const uint8_t* uid, uint8_t uidLength,
                          const uint8_t sensRes[2], uint8_t selRes) {
    tag_.clear();
    uidLength = min<uint8_t>(uidLength, sizeof(tag_.uid));
    memcpy(tag_.uid, uid, uidLength);
    tag_.uidLength = uidLength;
    if (sensRes) {
        tag_.sensRes[0] = sensRes[0];
        tag_.sensRes[1] = sensRes[1];
    }
    tag_.selRes = selRes;
    tag_.present = uidLength > 0;
}

bool NfcHsuReader::detectTarget() {
    const uint8_t params[2] = {0x01, 0x00};
    uint8_t response[32] = {};
    size_t responseLength = 0;

    if (!sendCommand(PN532_COMMAND_IN_LIST_PASSIVE_TARGET,
                     params, sizeof(params), response, sizeof(response),
                     responseLength, 250, false)) {
        tag_.clear();
        return false;
    }

    if (responseLength < 1 || response[0] == 0) {
        tag_.clear();
        return true;
    }

    // Payload after D5 4B: NbTg,Tg,SENS_RES[2],SEL_RES,NFCIDLength,NFCID...
    if (responseLength < 7) {
        tag_.clear();
        return false;
    }
    const uint8_t uidLength = response[5];
    if (uidLength == 0 || uidLength > sizeof(tag_.uid) ||
        static_cast<size_t>(6 + uidLength) > responseLength) {
        tag_.clear();
        return false;
    }

    const uint8_t sensRes[2] = {response[2], response[3]};
    const uint8_t selRes = response[4];
    setTag(&response[6], uidLength, sensRes, selRes);
    needsReselect_ = false; // detection selected this tag on this antenna
    return true;
}

void NfcHsuReader::update() {
    // Every normal scan acquires EXCLUSIVE RF ownership first.
    if (online_ && controller_ && controller_->acquire(*this)) {
        detectTarget();
    } else {
        tag_.clear();
    }
}

bool NfcHsuReader::inDataExchange(const uint8_t* data, size_t dataLen,
                                  uint8_t* out, size_t outCap, size_t& outLen,
                                  uint32_t timeoutMs) {
    outLen = 0;
    if (!online_ || !tag_.present || !data || dataLen == 0 || dataLen > 48) {
        return false;
    }

    uint8_t params[52] = {};
    params[0] = 0x01; // Tg
    memcpy(&params[1], data, dataLen);

    uint8_t response[40] = {};
    size_t responseLen = 0;
    if (!sendCommand(PN532_COMMAND_IN_DATA_EXCHANGE,
                     params, dataLen + 1,
                     response, sizeof(response), responseLen, timeoutMs, false)) {
        return false;
    }
    if (responseLen < 1 || (response[0] & 0x3F) != 0) {
        return false;
    }

    const size_t returned = responseLen - 1;
    if (returned > outCap || (returned > 0 && !out)) {
        return false;
    }
    if (returned > 0) {
        memcpy(out, &response[1], returned);
    }
    outLen = returned;
    return true;
}

bool NfcHsuReader::inCommunicateThru(const uint8_t* data, size_t dataLen,
                                     uint8_t* out, size_t outCap, size_t& outLen,
                                     uint32_t timeoutMs) {
    outLen = 0;
    if (!online_ || !tag_.present || !data || dataLen == 0 || dataLen > 48) {
        return false;
    }

    uint8_t response[40] = {};
    size_t responseLen = 0;
    if (!sendCommand(PN532_COMMAND_IN_COMMUNICATE_THRU,
                     data, dataLen,
                     response, sizeof(response), responseLen, timeoutMs, false)) {
        return false;
    }
    if (responseLen < 1 || (response[0] & 0x3F) != 0) {
        return false;
    }

    const size_t returned = responseLen - 1;
    if (returned > outCap || (returned > 0 && !out)) {
        return false;
    }
    if (returned > 0) {
        memcpy(out, &response[1], returned);
    }
    outLen = returned;
    return true;
}

bool NfcHsuReader::writeType2Page(uint8_t page, const uint8_t data[4]) {
    const uint8_t command[6] = {
        TYPE2_WRITE, page, data[0], data[1], data[2], data[3]
    };
    size_t responseLength = 0;
    return inDataExchange(command, sizeof(command), nullptr, 0, responseLength, 300) &&
           responseLength == 0;
}

bool NfcHsuReader::readType2Block(uint8_t startPage, uint8_t out[16]) {
    const uint8_t command[2] = {TYPE2_READ, startPage};
    size_t responseLength = 0;
    return inDataExchange(command, sizeof(command), out, 16, responseLength, 300) &&
           responseLength == 16;
}

bool NfcHsuReader::reselectSameTarget(const uint8_t* expectedUid, uint8_t expectedUidLength) {
    if (!expectedUid || expectedUidLength == 0) {
        return false;
    }

    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
        if (detectTarget() && tag_.present &&
            tag_.uidLength == expectedUidLength &&
            memcmp(tag_.uid, expectedUid, expectedUidLength) == 0) {
            return true;
        }
        delay(12);
    }
    return false;
}


bool NfcHsuReader::eraseNtag21xUserMemory() {
    if (!ensureTagSelected()) {
        return false;
    }

    const Ntag21xKind kind = identifyNtag21x();
    const size_t userBytes = ntag21xUserBytes(kind);

    if (userBytes == 0) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s effacement refuse : type=%s\n",
            name_,
            ntag21xKindName(kind)
        );
        return false;
    }

    // Taille maximale = NTAG216.
    // Seuls userBytes octets seront utilises.
    static const uint8_t zeros[888] = {};

    W3_LOG.printf(
        "[W3 NFC-MAINT] %s erase %s : %u octets utilisateur\n",
        name_,
        ntag21xKindName(kind),
        static_cast<unsigned>(userBytes)
    );

    if (!writeUserPages(
            NTAG_USER_FIRST_PAGE,
            zeros,
            userBytes
        )) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s WRITE FAILED\n",
            name_
        );
        return false;
    }

    if (!verifyUserPages(
            NTAG_USER_FIRST_PAGE,
            zeros,
            userBytes
        )) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s VERIFY FAILED\n",
            name_
        );
        return false;
    }

    W3_LOG.printf(
        "[W3 NFC-MAINT] %s ERASE + VERIFY OK (%s)\n",
        name_,
        ntag21xKindName(kind)
    );

    return true;
}
Ntag21xKind NfcHsuReader::identifyNtag21x() {
    if (!ensureTagSelected()) {
        return Ntag21xKind::UNKNOWN;
    }

    const uint8_t command[1] = {TYPE2_GET_VERSION};
    uint8_t version[8] = {};
    size_t responseLength = 0;
    if (!inCommunicateThru(command, sizeof(command),
                           version, sizeof(version), responseLength, 300) ||
        responseLength != sizeof(version)) {
        return Ntag21xKind::UNKNOWN;
    }

    if (version[0] != 0x00 || version[1] != 0x04 || version[2] != 0x04 ||
        version[3] != 0x02 || version[4] != 0x01 || version[5] != 0x00 ||
        version[7] != 0x03) {
        return Ntag21xKind::OTHER;
    }

    switch (version[6]) {
        case 0x0F: return Ntag21xKind::NTAG213;
        case 0x11: return Ntag21xKind::NTAG215;
        case 0x13: return Ntag21xKind::NTAG216;
        default: return Ntag21xKind::OTHER;
    }
}


bool NfcHsuReader::readMifareClassicBlock(
    uint8_t block, const uint8_t keyA[6], uint8_t out[16]
) {
    if (!keyA || !out || !ensureTagSelected() || tag_.uidLength < 4) {
        return false;
    }

    uint8_t expectedUid[sizeof(tag_.uid)] = {};
    const uint8_t expectedUidLength = tag_.uidLength;
    memcpy(expectedUid, tag_.uid, expectedUidLength);

    for (uint8_t attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0 && !reselectSameTarget(expectedUid, expectedUidLength)) {
            return false;
        }

        const uint8_t auth[12] = {
            MIFARE_CLASSIC_AUTH_A, block,
            keyA[0], keyA[1], keyA[2], keyA[3], keyA[4], keyA[5],
            expectedUid[0], expectedUid[1], expectedUid[2], expectedUid[3]
        };
        size_t authLen = 0;
        if (!inDataExchange(auth, sizeof(auth), nullptr, 0, authLen, 350) || authLen != 0) {
            continue;
        }

        const uint8_t readCmd[2] = {MIFARE_CLASSIC_READ, block};
        size_t readLen = 0;
        if (inDataExchange(readCmd, sizeof(readCmd), out, 16, readLen, 350) &&
            readLen == 16) {
            return true;
        }
    }
    return false;
}

bool NfcHsuReader::writeUserPages(uint8_t startPage, const uint8_t* data, size_t length) {
    if (!data || length == 0 || (length % 4) != 0 || !ensureTagSelected()) {
        return false;
    }

    const size_t pageCount = length / 4;
    const size_t endPage = static_cast<size_t>(startPage) + pageCount - 1;
    const Ntag21xKind kind = identifyNtag21x();
    const uint8_t userLastPage = ntag21xUserLastPage(kind);

    if (!userLastPage ||
        startPage < NTAG_USER_FIRST_PAGE ||
        endPage > userLastPage) {
        return false;
    }

    uint8_t expectedUid[sizeof(tag_.uid)] = {};
    const uint8_t expectedUidLength = tag_.uidLength;
    memcpy(expectedUid, tag_.uid, expectedUidLength);

    for (size_t i = 0; i < pageCount; ++i) {
        const uint8_t page = static_cast<uint8_t>(startPage + i);
        bool pageOk = false;
        for (uint8_t attempt = 1; attempt <= 3; ++attempt) {
            if (writeType2Page(page, &data[i * 4])) {
                pageOk = true;
                delay(6);
                break;
            }

            W3_LOG.printf(
                "[W3 NFC] %s-HSU Type2 WRITE retry page=%u attempt=%u/3\n",
                name_, static_cast<unsigned>(page), static_cast<unsigned>(attempt)
            );
            if (attempt < 3) {
                delay(10);
                reselectSameTarget(expectedUid, expectedUidLength);
            }
        }

        if (!pageOk) {
            W3_LOG.printf(
                "[W3 NFC] %s-HSU Type2 WRITE failed page=%u (%u/%u)\n",
                name_, static_cast<unsigned>(page), static_cast<unsigned>(i + 1),
                static_cast<unsigned>(pageCount)
            );
            return false;
        }
    }
    return true;
}

bool NfcHsuReader::readUserPages(uint8_t startPage, uint8_t* data, size_t length) {
    if (!data || !length || (length % 4) != 0 || !ensureTagSelected()) {
        return false;
    }

    const Ntag21xKind kind = identifyNtag21x();
    const uint8_t userLastPage = ntag21xUserLastPage(kind);
    const size_t pageCount = length / 4;
    const size_t endPage = static_cast<size_t>(startPage) + pageCount - 1;

    if (!userLastPage ||
        startPage < NTAG_USER_FIRST_PAGE ||
        endPage > userLastPage) {
        return false;
    }
    uint8_t expected[10] = {};
    const uint8_t uid_length = tag_.uidLength;
    memcpy(expected, tag_.uid, uid_length);
    if (!reselectSameTarget(expected, uid_length)) return false;
    for (size_t offset = 0; offset < length; offset += 16) {
        uint8_t block[16] = {};
        if (!readType2Block(static_cast<uint8_t>(startPage + offset / 4), block)) return false;
        memcpy(data + offset, block, min(static_cast<size_t>(16), length - offset));
    }
    return reselectSameTarget(expected, uid_length);
}

bool NfcHsuReader::verifyUserPages(uint8_t startPage, const uint8_t* data, size_t length) {
    if (!data || length == 0 || (length % 4) != 0 || !ensureTagSelected()) {
        return false;
    }

    const size_t pageCount = length / 4;
    const size_t endPage = static_cast<size_t>(startPage) + pageCount - 1;
    const Ntag21xKind kind = identifyNtag21x();
    const uint8_t userLastPage = ntag21xUserLastPage(kind);

    if (!userLastPage ||
        startPage < NTAG_USER_FIRST_PAGE ||
        endPage > userLastPage) {
        return false;
    }

    uint8_t expectedUid[sizeof(tag_.uid)] = {};
    const uint8_t expectedUidLength = tag_.uidLength;
    memcpy(expectedUid, tag_.uid, expectedUidLength);

    size_t offset = 0;
    while (offset < length) {
        const uint8_t page = static_cast<uint8_t>(startPage + (offset / 4));
        uint8_t block[16] = {};
        bool readOk = false;

        for (uint8_t attempt = 1; attempt <= 3; ++attempt) {
            if (readType2Block(page, block)) {
                readOk = true;
                break;
            }
            W3_LOG.printf(
                "[W3 NFC] %s-HSU Type2 READ retry page=%u attempt=%u/3\n",
                name_, static_cast<unsigned>(page), static_cast<unsigned>(attempt)
            );
            if (attempt < 3) {
                delay(10);
                reselectSameTarget(expectedUid, expectedUidLength);
            }
        }

        if (!readOk) {
            W3_LOG.printf("[W3 NFC] %s-HSU Type2 READ failed page=%u\n",
                          name_, static_cast<unsigned>(page));
            return false;
        }

        const size_t remaining = length - offset;
        const size_t compareLength = remaining < sizeof(block) ? remaining : sizeof(block);
        if (memcmp(block, &data[offset], compareLength) != 0) {
            W3_LOG.printf("[W3 NFC] %s-HSU VERIFY mismatch page=%u offset=%u\n",
                          name_, static_cast<unsigned>(page), static_cast<unsigned>(offset));
            return false;
        }
        offset += compareLength;
    }
    return true;
}


void Nfc::latchRfFault(const char* reason) {
    if (!rfFault_) {
        W3_LOG.printf("[W3 NFC-RF] FATAL fail-closed: %s ; NFC suspended until reboot\n",
                      reason ? reason : "unknown");
    }
    rfFault_ = true;
    rfOwner_ = nullptr;
    left_.tag_.clear();
    right_.tag_.clear();
}

bool Nfc::acquire(NfcHsuReader& requested) {
    if (rfFault_ || !left_.online_ || !right_.online_)
        return false;
    if (&requested != &left_ && &requested != &right_)
        return false;
    if (rfOwner_ == &requested && requested.rfKnown_ && requested.rfOn_)
        return true;

    NfcHsuReader& other = (&requested == &left_) ? right_ : left_;
    // SAFETY ORDER: OFF other (ACK), then ON requested (ACK).
    // No concurrent physical NFC jobs exist in RF1.
    if (!other.rfKnown_ || other.rfOn_) {
        if (!other.setRfField(false)) {
            latchRfFault("peer RF OFF not confirmed");
            return false;
        }
    }
    delay(4); // RF field decay / near-field settling
    if (!requested.setRfField(true)) {
        latchRfFault("selected reader RF ON not confirmed");
        return false;
    }
    delay(6); // new RF field and tag activation settling
    rfOwner_ = &requested;
    ++rfSwitchCount_;
    return true;
}

bool Nfc::begin() {
    rfOwner_ = nullptr;
    rfFault_ = true;
    rfSwitchCount_ = 0;
    lastRfReportMs_ = millis();
    lastScanMs_ = 0;
    scanLeftNext_ = true;
    left_.controller_ = this;
    right_.controller_ = this;

    const bool leftOk = left_.begin();
    const bool rightOk = right_.begin();

    W3_LOG.printf("[W3 NFC] left  : %s (HSU RX=%d TX=%d)\n",
                  leftOk ? "OK" : "ERROR", 47, 48);
    W3_LOG.printf("[W3 NFC] right : %s (HSU RX=%d TX=%d)\n",
                  rightOk ? "OK" : "ERROR", 41, 18);
    if (!leftOk || !rightOk) {
        W3_LOG.println("[W3 NFC-RF] FAIL CLOSED: both readers + confirmed RF OFF required");
        return false;
    }
    rfFault_ = false;
    W3_LOG.println("[W3 NFC-RF] FIX-N-RF1 ready: both RF OFF, exclusive RF switching");
    return true;
}

void Nfc::update() {
    if (rfFault_) return;
    const uint32_t now = millis();

    // Keep the original UI-friendly alternating scan cadence.
    if (lastScanMs_ != 0 && (uint32_t)(now - lastScanMs_) < 60)
        return;
    lastScanMs_ = now;

    if (scanLeftNext_) left_.update();
    else right_.update();
    scanLeftNext_ = !scanLeftNext_;

    if ((uint32_t)(millis() - lastRfReportMs_) >= 10000UL) {
        lastRfReportMs_ = millis();
        W3_LOG.printf("[W3 NFC-RF] MUX switches=%lu owner=%s healthy=%d L=%d R=%d\n",
                      static_cast<unsigned long>(rfSwitchCount_),
                      rfOwner_ ? rfOwner_->name_ : "NONE", rfFault_ ? 0 : 1,
                      left_.tag_.present ? 1 : 0, right_.tag_.present ? 1 : 0);
    }
}

} // namespace w3
