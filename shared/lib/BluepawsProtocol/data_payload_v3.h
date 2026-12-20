#pragma once
// BluePaws Data Payload v3. See docs/protocol/DATA_PAYLOAD_V3.md.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "bp_hmac_sha256.h"

namespace bluepaws::v3 {
constexpr uint8_t version = 3;
constexpr size_t body_size = 56, tag_size = 8, size = body_size + tag_size;
using Frame = uint8_t[size];
using Key = uint8_t[32];

enum class Type : uint8_t { Report, Ack, Command, Wake, Requested };
enum Valid : uint16_t {
    Time = 1, Reference = 2, Position = 4, Accuracy = 8,
    Age = 16, Satellites = 32, Altitude = 64, Ttff = 128,
    Activity = 256, Voltage = 512, Soc = 1024, Power = 2048,
    Firmware = 4096, Reset = 8192, Uptime = 16384, Boot = 32768
};

struct Payload {
    uint16_t source{}, destination{}, sequence{};
    Type type{};
    uint32_t fix_time{};
    uint16_t reference{};
    uint8_t status{}, profile{}, flags{};
    uint16_t valid{};
    int32_t latitude{}, longitude{};
    uint16_t accuracy{}, age{};
    uint8_t satellites{};
    int16_t altitude{};
    uint8_t ttff{}, activity{};
    uint16_t mv{};
    uint8_t soc{}, power{};
    uint16_t firmware{};
    uint8_t reset{};
    uint32_t uptime{};
    uint16_t boot{};
    uint8_t action{}, value{}, result{};

    // Only repeat-finder commands use offsets 51..54.
    uint16_t duration{}, interval{};

    bool has(Valid bit) const { return (valid & bit) != 0; }
    bool sane() const {
        if (!source || source == 0xffff || source == destination ||
            type > Type::Requested || status > 3 || profile > 4 || (flags & 0xf0) ||
            (power & 0xf8) || soc > 100 ||
            latitude < -900000000 || latitude > 900000000 ||
            longitude < -1800000000 || longitude > 1800000000) return false;
        if (!has(Position) && (has(Time) || has(Age) || has(Accuracy) ||
            has(Altitude) || (flags & 4))) return false;
        if (type == Type::Command && action == 3) {
            if (duration < 10 || duration > 14400 || interval < 10 || interval > 600) return false;
        } else if (duration || interval) return false;
        if (type == Type::Ack) return has(Reference);
        if (type == Type::Command) return action != 0 && result == 0;
        return !action && !value && !result;
    }
};

inline uint16_t get16(const uint8_t *p) {
    return uint16_t(p[0] | (uint16_t(p[1]) << 8));
}
inline uint32_t get32(const uint8_t *p) {
    return get16(p) | (uint32_t(get16(p+2)) << 16);
}
inline void put16(uint8_t *p, uint16_t n) {
    p[0] = uint8_t(n);
    p[1] = uint8_t(n >> 8);
}
inline void put32(uint8_t *p, uint32_t n) {
    put16(p, uint16_t(n));
    put16(p+2, uint16_t(n >> 16));
}

// Invalid measurements and spare bytes always serialize as zero.
inline void body(const Payload &m, uint8_t *b) {
    std::memset(b, 0, body_size);
    b[0] = version;
    put16(b+1, m.source);
    put16(b+3, m.destination);
    put16(b+5, m.sequence);
    b[7] = uint8_t(m.type);
    if (m.has(Time)) put32(b+8, m.fix_time);
    if (m.has(Reference)) put16(b+12, m.reference);
    b[14] = uint8_t((m.profile << 4) | m.status);
    b[15] = m.flags;
    put16(b+16, m.valid);
    if (m.has(Position)) {
        put32(b+18, uint32_t(m.latitude));
        put32(b+22, uint32_t(m.longitude));
    }
    if (m.has(Accuracy)) put16(b+26, m.accuracy);
    if (m.has(Age)) put16(b+28, m.age);
    if (m.has(Satellites)) b[30] = m.satellites;
    if (m.has(Altitude)) put16(b+31, uint16_t(m.altitude));
    if (m.has(Ttff)) b[33] = m.ttff;
    if (m.has(Activity)) b[34] = m.activity;
    if (m.has(Voltage)) put16(b+35, m.mv);
    if (m.has(Soc)) b[37] = m.soc;
    if (m.has(Power)) b[38] = m.power;
    if (m.has(Firmware)) put16(b+39, m.firmware);
    if (m.has(Reset)) b[41] = m.reset;
    if (m.has(Uptime)) put32(b+42, m.uptime);
    if (m.has(Boot)) put16(b+46, m.boot);
    b[48] = m.action;
    b[49] = m.value;
    b[50] = m.result;
    put16(b+51, m.duration);
    put16(b+53, m.interval);
}

inline bool encode(const Payload &m, const Key &key, Frame &b) {
    if (!m.sane()) return false;
    body(m, b);
    bp_hmac_sha256_truncated8(key, sizeof(key), b, body_size, b+body_size);
    return true;
}

// Verify must authenticate the following eight tag bytes with the source key.
template<class Verify>
bool decode(const uint8_t *b, size_t len, Verify verify, Payload &out) {
    if (!b || len != size || b[0] != version || !verify(get16(b+1), b, body_size))
        return false;
    Payload m{};
    m.source = get16(b+1);
    m.destination = get16(b+3);
    m.sequence = get16(b+5);
    m.type = Type(b[7]);
    m.fix_time = get32(b+8);
    m.reference = get16(b+12);
    m.status = b[14] & 15;
    m.profile = b[14] >> 4;
    m.flags = b[15];
    m.valid = get16(b+16);
    m.latitude = int32_t(get32(b+18));
    m.longitude = int32_t(get32(b+22));
    m.accuracy = get16(b+26);
    m.age = get16(b+28);
    m.satellites = b[30];
    m.altitude = int16_t(get16(b+31));
    m.ttff = b[33];
    m.activity = b[34];
    m.mv = get16(b+35);
    m.soc = b[37];
    m.power = b[38];
    m.firmware = get16(b+39);
    m.reset = b[41];
    m.uptime = get32(b+42);
    m.boot = get16(b+46);
    m.action = b[48];
    m.value = b[49];
    m.result = b[50];
    m.duration = get16(b+51);
    m.interval = get16(b+53);
    if (!m.sane()) return false;
    uint8_t canonical[body_size];
    body(m, canonical);
    if (std::memcmp(b, canonical, body_size)) return false;
    out = m;
    return true;
}
} // namespace bluepaws::v3
