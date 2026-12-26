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

// Reject isolated load spikes. Commit sustained changes directly, without
// a slow countdown after USB is unplugged. Use hysteresis near SOC boundaries.
struct BatteryEstimate {
    uint16_t readings[5]{};
    unsigned cursor = 0, count = 0, invalid = 0;
    int shown = -1;
    int update(uint32_t mv) {
        if (e32r28tBatteryPercent(mv) < 0) {
            if (++invalid >= 3) { count = cursor = 0; shown = -1; }
            return shown;
        }
        invalid = 0;
        readings[cursor] = mv;
        cursor = (cursor + 1) % 5;
        if (count < 5) ++count;
        if (count < 3) return shown;
        uint16_t sorted[5];
        for (unsigned i = 0; i < count; ++i) {
            unsigned j = i;
            while (j && sorted[j - 1] > readings[i]) { sorted[j] = sorted[j - 1]; --j; }
            sorted[j] = readings[i];
        }
        const int soc = e32r28tBatteryPercent(sorted[count / 2]);
        if (shown < 0 || soc - shown >= 3 || shown - soc >= 3 ||
            (soc <= 15 && shown > 15) || soc == 0 || soc == 100) shown = soc;
        return shown;
    }
};
