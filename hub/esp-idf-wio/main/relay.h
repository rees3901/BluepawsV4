#pragma once
#include "../../../shared/lib/BluepawsProtocol/v3_link.h"
#include <cstdint>

namespace relay {
struct Report {
    bluepaws::v3::Frame frame;
    int64_t receivedUs;
    int16_t rssi;
    float snr;
};
struct Command {
    bluepaws::v3::Payload message;
    int64_t deadlineUs;
    uint32_t expires;
};
void start();
void enqueue(const Report& report);
bool pending(Command& command);
}
