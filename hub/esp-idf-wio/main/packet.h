#pragma once
#include "../../../shared/lib/BluepawsProtocol/data_payload_v3.h"
#include "bluepaws/cat_store.h"

namespace bluepaws::packet {
constexpr uint16_t hub_id(const char *hex) {
    unsigned id = 0;
    for (int i = 0; i < 4; ++i) {
        char c = hex[i];
        if (c >= 'a' && c <= 'f') c -= 'a' - 'A';
        if (c >= '0' && c <= '9') id = id * 16 + (c - '0');
        else if (c >= 'A' && c <= 'F') id = id * 16 + (c - 'A' + 10);
        else return 0;
    }
    return hex[4] == 0 ? uint16_t(id) : 0;
}

template<class Verify>
bool decode_report(const uint8_t *buf, size_t len, uint16_t hub, Verify verify, CatTelemetry &out) {
    v3::Payload m{};
    if (!hub || (hub & 15) || !v3::decode(buf, len, verify, m) ||
        m.destination != hub || !(m.source & 15) ||
        m.type == v3::Type::Ack || m.type == v3::Type::Command) return false;

    CatTelemetry t{};
    t.device_id = m.source;
    t.sequence = m.sequence;
    t.observed_at = m.fix_time;
    t.latitude_e7 = m.latitude;
    t.longitude_e7 = m.longitude;
    t.position_valid = m.has(v3::Position);
    t.battery_mv = m.mv;
    t.battery_percent = m.soc;
    t.status_code = m.status;
    t.power_profile_code = m.profile;
    t.flags = m.flags;
    t.payload_v3 = true;
    t.valid_fields = m.valid;
    t.message_type = uint8_t(m.type);
    t.accuracy_m = m.accuracy;
    t.fix_age_s = m.age;
    t.link = TelemetryLink::LoRa;
    t.source = TelemetrySource::LoRa;
    out = t;
    return true;
}
} // namespace bluepaws::packet
