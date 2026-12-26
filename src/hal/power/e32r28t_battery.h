#pragma once
#include <stdint.h>

// Approximate single-cell LiPo SOC under light load. Not a fuel gauge.
// Invalid ADC readings use -1 so 0% remains a valid result.
inline int e32r28tBatteryPercent(uint32_t mv) {
    if (mv < 2800 || mv > 4350) return -1;
    struct Point { uint16_t mv; uint8_t percent; };
    static constexpr Point points[] = {
        {3300, 0}, {3500, 5}, {3600, 10}, {3650, 15}, {3700, 25},
        {3750, 40}, {3800, 50}, {3900, 70}, {4000, 85}, {4100, 95}, {4200, 100}
    };
    if (mv <= points[0].mv) return 0;
    for (unsigned i = 1; i < sizeof(points) / sizeof(points[0]); ++i) {
        const Point &hi = points[i], &lo = points[i - 1];
        if (mv <= hi.mv) {
            uint32_t range = hi.mv - lo.mv;
            return lo.percent + ((mv - lo.mv) * (hi.percent - lo.percent) + range / 2) / range;
        }
    }
    return 100;
}
