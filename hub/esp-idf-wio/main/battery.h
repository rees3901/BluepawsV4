#pragma once
#include <cstdint>

namespace wio_battery {
// AIN0 to ground, PGA +/-4.096 V, 125 uV/count and a 2:1 divider.
// Zero is the unavailable sentinel, never an empty battery.
constexpr unsigned millivolts(int raw) {
    return raw >= 10000 && raw <= 17600 ? (raw + 2) / 4 : 0;
}

// L2 Pro open-circuit curve at 10% intervals. Under load or charging
// this remains an estimate, even with a calibrated voltage measurement.
constexpr unsigned percent(unsigned mv) {
    constexpr unsigned curve[]{3300,3482,3623,3663,3687,3710,
                               3745,3800,3864,4040,4180};
    if (mv <= curve[0]) return 0;
    for (unsigned i=1; i<=10; ++i) {
        if (mv <= curve[i]) {
            unsigned span=curve[i]-curve[i-1];
            return (i-1)*10 + ((mv-curve[i-1])*10 + span/2)/span;
        }
    }
    return 100;
}
constexpr bool fresh(int64_t age_us) {
    return age_us >= 0 && age_us < 15000000;
}
static_assert(millivolts(14840)==3710 && millivolts(16720)==4180);
static_assert(!millivolts(-1) && !millivolts(0) && !millivolts(32767));
static_assert(percent(3200)==0 && percent(3710)==50 && percent(4110)==95 && percent(4200)==100);
static_assert(fresh(5000000) && !fresh(15000000));
}
