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
 BatteryEstimate g;
    for(int i=0;i<5;++i)g.update(4010);
    int start=g.shown;
    for(int i=0;i<200;++i)assert(g.update(i%6==0?3910:4010+(i%3-1)*8)==start);
    for(int i=0;i<5;i++)assert(g.update(4010)==start);
    assert(g.update(3910)==start);
    assert(g.update(3910)==start);
    assert(g.update(3910)==72);
    assert(g.update(0)==72 && g.update(0)==72 && g.update(0)==-1);
    for(int i=0;i<3;i++)g.update(3650);
    assert(g.shown==15);
    std::puts("E32R28T voltage curve: 1551 valid readings monotonic; endpoints/unknown/low threshold OK");
}
