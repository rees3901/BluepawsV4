#pragma once
#include "data_payload_v3.h"

namespace bluepaws::v3 {
enum Action : uint8_t { Profile = 1, Flash, Repeat, Stop, Status, ForceReport };
constexpr uint16_t wio = 0x0040;
constexpr uint32_t windowMs = 10000;

// Receipts have no action. Commands reference the currently open uplink.
// The per-collar key authenticates both directions of this individual link.
inline Payload reply(const Payload& in, uint16_t seq, Type type = Type::Ack) {
    Payload out{};
    out.type = type;
    out.source = in.destination;
    out.destination = in.source;
    out.sequence = seq;
    out.valid = Reference;
    out.reference = in.sequence;
    return out;
}

inline bool downlink(const Payload& m, uint16_t collar, uint16_t uplink) {
    if (!m.sane() || m.source != wio || m.destination != collar ||
        m.valid != Reference || m.reference != uplink || m.flags || m.result) return false;
    if (m.type == Type::Ack) return !m.action && !m.value;
    if (m.type != Type::Command || !m.sequence) return false;
    if (m.action == Profile) return m.value <= 3;
    return m.action >= Flash && m.action <= ForceReport && !m.value;
}

inline bool applied(const Payload& m) {
    return m.sane() && m.type == Type::Ack && m.valid == Reference && m.reference &&
           m.destination == wio && (m.source & 15) && !m.result && !m.flags &&
           m.action >= Profile && m.action <= ForceReport &&
           (m.action == Profile ? m.profile == m.value && m.value <= 3 : !m.value);
}

// Persisted in the old NVS cache slot. Retries re-ACK without replaying effects.
struct Applied {
    uint16_t seq, duration, interval;
    uint8_t action, value;
    bool matches(const Payload& m) const {
        return seq == m.sequence && action == m.action && value == m.value &&
               duration == m.duration && interval == m.interval;
    }
};
} // namespace bluepaws::v3
