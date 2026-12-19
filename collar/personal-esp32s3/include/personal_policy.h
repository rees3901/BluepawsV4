#pragma once
#include <bp_config.h>
#include <data_payload_v3.h>

namespace personal {
namespace v3 = bluepaws::v3;
// RF address is independent of the old Heltec provisioning bundle and cloud ID.
constexpr uint16_t wioDestination = 0x0020;

struct Fix {
    uint32_t time;
    int32_t latitude, longitude;
    uint16_t accuracy;
    uint8_t satellites;
};

inline bool report(v3::Frame& frame, const v3::Key& key, uint16_t source,
                   uint16_t sequence, v3::Type type, uint8_t profile, bool home,
                   bool seen, bool failed, uint32_t now, Fix fix) {
    if (!(source & 15) || (type != v3::Type::Report && type != v3::Type::Requested &&
                           type != v3::Type::Wake)) return false;
    v3::Payload m{};
    m.source = source;
    m.destination = wioDestination;
    m.sequence = sequence;
    m.type = type;
    m.profile = profile;
    m.status = profile == PROFILE_LOST ? STATUS_LOST : home ? STATUS_HOME : STATUS_OUT_AND_ABOUT;
    m.flags = seen ? 1 : 0;
    m.valid = v3::Firmware;
    m.firmware = 0x0100;
    // No battery sensor on this board. Wake announces presence only.
    if (type != v3::Type::Wake) {
        if (failed && m.status != STATUS_HOME) m.flags |= 8;
        if (fix.time && now >= fix.time) {
            const uint32_t age = now - fix.time;
            m.valid |= v3::Time | v3::Position | v3::Age;
            m.fix_time = fix.time;
            m.latitude = fix.latitude;
            m.longitude = fix.longitude;
            m.age = uint16_t(age > UINT16_MAX ? UINT16_MAX : age);
            if (failed || age > GPS_STALE_THRESHOLD_S) m.flags |= 4;
            if (fix.accuracy) { m.valid |= v3::Accuracy; m.accuracy = fix.accuracy; }
            if (fix.satellites != 255) { m.valid |= v3::Satellites; m.satellites = fix.satellites; }
        }
    }
    return v3::encode(m, key, frame);
}
} // namespace personal
