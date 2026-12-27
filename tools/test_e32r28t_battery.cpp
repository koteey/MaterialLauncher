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

    BatteryEstimate c;
    uint32_t t = UINT32_MAX-45000;
    auto sample = [&](int mv, int samples) {
        while (samples--) c.update(mv, t += 6000);
    };
    sample(4010,5);
    int level = c.shown;
    sample(4170,1);
    sample(4010,6);
    assert(!c.charging);
    sample(4030,2);
    assert(!c.charging);
    sample(4030,1);
    assert(c.charging && c.shown == level);
    sample(4038,24);
    sample(4046,24);
    assert(c.charging);
    sample(3990,3);
    assert(!c.charging);
    sample(4050,3);
    assert(c.charging);
    sample(4050,40);
    assert(!c.charging);
    for(int i=1;i<=30;++i) sample(4050+i,1);
    assert(c.charging);
    sample(0,3);
    assert(!c.charging && c.shown == -1);
    sample(4200,50);
    assert(!c.charging);
    std::puts("Charge onset, spikes, unchanged SOC, timeout, invalid ADC, unplug and restart OK");
}
