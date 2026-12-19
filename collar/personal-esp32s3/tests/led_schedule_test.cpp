#include <cassert>
#include "led_schedule.h"
#include "personal_policy.h"
int main() {
    personal::LedSchedule s;
    assert(!s.repeat(0,600,60)); assert(!s.repeat(100,600,1));
    assert(s.repeat(100,600,60)); assert(s.due(100,false));
    assert(!s.due(159,false)); assert(s.wake(120,false)==160);
    assert(s.due(160,false)); assert(s.due(699,false));
    assert(!s.due(700,false)); assert(!s.wake(700,false));
    s.enterLost(); assert(s.due(800,true)); assert(!s.due(859,true));
    s.stop(); assert(!s.due(900,true)); assert(!s.wake(900,true));
    s.enterLost(); assert(s.due(1000,true));
    assert(s.accept(65534)); assert(!s.accept(65534)); assert(s.accept(1)); assert(!s.accept(65533));
    assert(!s.repeat(100,9,60)); assert(!s.repeat(100,14401,60));
    assert(!s.repeat(100,600,9)); assert(!s.repeat(100,600,601));
    assert(s.repeat(2000,14400,10)); assert(s.due(2000,false));
    assert(!s.due(2009,false)); assert(s.due(2010,false));
    auto restored = s; assert(restored.intervalSeconds==10);
    assert(restored.wake(2011,false)==2020); assert(!restored.due(16400,false));
    assert(s.repeat(2000,14400,600)); assert(s.due(2000,false));
    assert(!s.due(2599,false)); assert(s.due(2600,false));
    s.stop(); s.enterLost(); assert(s.due(3000,true));
    assert(!s.due(3059,true)); assert(s.due(3060,true));
}
