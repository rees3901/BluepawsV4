#include <cassert>
#include <cstdio>
#include "personal_policy.h"
#include "../../../hub/esp-idf-wio/main/packet.h"

int main() {
    using namespace bluepaws;
    v3::Frame b{};
    v3::Key key{};
    for (unsigned i = 0; i < sizeof(key); ++i) key[i] = uint8_t(i);
    auto verify = [&](uint16_t id, const uint8_t* p, size_t n) {
        uint8_t tag[8];
        bp_hmac_sha256_truncated8(key, sizeof(key), p, n, tag);
        return id == 3001 && !memcmp(tag, p+n, sizeof(tag));
    };
    CatTelemetry t{};
    auto read = [&]() { return packet::decode_report(b, sizeof(b), 0x0040, verify, t); };
    personal::Fix fix{1791061200, 519059786, -22394294, 10, 8};
    auto send = [&](v3::Type type, uint32_t now, bool failed = false, uint16_t seq = 65432) {
        assert(personal::report(b, key, 3001, seq, type, PROFILE_NORMAL,
                                false, false, failed, now, fix));
        assert(read() && t.payload_v3 && t.sequence == seq && t.message_type == uint8_t(type));
        assert(!(t.valid_fields & (v3::Voltage | v3::Soc)));
    };
    send(v3::Type::Report, fix.time + 2);
    for (auto byte : b) printf("%02x", byte);
    puts("");
    assert(t.position_valid && t.observed_at == fix.time && t.fix_age_s == 2 && !t.flags);
    assert(!packet::decode_report(b, sizeof(b), 0x0030, verify, t));
    b[20] ^= 1;
    assert(!read());
    send(v3::Type::Wake, 0, false, 65535);
    assert(!t.position_valid && !t.observed_at && t.valid_fields == v3::Firmware);
    send(v3::Type::Requested, fix.time + 90000, true, 0);
    assert(t.flags == 12 && t.fix_age_s == 65535 && t.observed_at == fix.time);
    send(v3::Type::Report, fix.time-1);
    assert(!t.position_valid);
    fix = {};
    send(v3::Type::Report, 0, true);
    assert(!t.position_valid && t.flags == 8);
    assert(personal::report(b,key,3001,1,v3::Type::Wake,PROFILE_NORMAL,true,true,false,0,fix));
    assert(read() && t.flags == 1 && t.status_code == STATUS_HOME);
    assert(!personal::report(b,key,3001,1,v3::Type::Ack,1,false,false,false,0,fix));
    assert(!personal::report(b,key,3008,1,v3::Type::Report,1,false,false,false,0,fix));
    v3::Payload uplink{};
    uplink.source=3001; uplink.destination=v3::wio;
    auto cmd=v3::reply(uplink,19);
    assert(v3::downlink(cmd,3001,0));
    assert(!v3::downlink(cmd,3002,0) && !v3::downlink(cmd,3001,1));
    cmd.type=v3::Type::Command;
    cmd.action=v3::Repeat;
    assert(!v3::downlink(cmd,3001,0));
    cmd.duration=600; cmd.interval=60;
    assert(v3::downlink(cmd,3001,0) && v3::encode(cmd,key,b));
    auto hubVerify=[&](uint16_t id,const uint8_t* data,size_t n) {
        return id==v3::wio && verify(3001,data,n);
    };
    v3::Payload decoded{};
    assert(v3::decode(b,sizeof(b),hubVerify,decoded));
    v3::Applied cached{19,600,60,v3::Repeat,0};
    assert(cached.matches(decoded));
    b[51]^=1;
    assert(!v3::decode(b,sizeof(b),hubVerify,decoded));
    auto result=v3::reply(cmd,20);
    result.action=v3::Repeat;
    assert(v3::applied(result) && v3::encode(result,key,b) && !read());
    result.result=1;
    assert(!v3::applied(result));
    puts("PASS: XIAO to Wio Data Payload V3");
}
