#include "../src/hal/power/e32r28t_battery.h"
#include <cassert>
#include <cstdio>

int main() {
    assert(e32r28tBatteryPercent(0) == -1);
    assert(e32r28tBatteryPercent(2799) == -1);
    assert(e32r28tBatteryPercent(2800) == 0);
    assert(e32r28tBatteryPercent(3300) == 0);
    assert(e32r28tBatteryPercent(3500) == 5);
    assert(e32r28tBatteryPercent(3650) == 15);
    assert(e32r28tBatteryPercent(3800) == 50);
    assert(e32r28tBatteryPercent(4200) == 100);
    assert(e32r28tBatteryPercent(4350) == 100);
    assert(e32r28tBatteryPercent(4351) == -1);
    int prior = 0;
    for (unsigned mv = 2800; mv <= 4350; ++mv) {
        int now = e32r28tBatteryPercent(mv);
        assert(now >= prior && now <= 100);
        prior = now;
    }
    std::puts("E32R28T voltage curve: 1551 valid readings monotonic; endpoints/unknown/low threshold OK");
}
