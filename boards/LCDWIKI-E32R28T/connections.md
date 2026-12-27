# LCDWIKI E32R28T / E32R28T-1, resistive 2.8-inch

Optional exact-board build derived from CYD-2432S028. The base CYD build
continues to omit battery support because GPIO34 is its light sensor.

The LCDWIKI manual (figure 3.15, PDF page 18) shows BAT+ at a 100k/100k
divider output BAT_ADC; the pin table maps this to GPIO34 (ADC1 input).
Use the calibrated ADC millivolt API at 11dB and multiply by two.
The battery percentage is a voltage-based approximation, not a fuel gauge;
loading and charging can shift the indicated level. The board does not
expose a digital charging status or reliable battery-presence signal;
the lightning icon estimates charging from a sustained rise in filtered voltage. Changes in load can cause false indications. A missing cell may still give a
plausible voltage while USB is connected. Invalid readings display "--".
The red gauge at 15% or below is a visual low-charge warning only,
not a substitute for cell undervoltage protection.

Official documentation:
- https://www.lcdwiki.com/res/E32R28T/2.8inch_ESP32-32E_E32R28T_E32N28T_User_Manual.pdf#page=18
- https://www.lcdwiki.com/res/E32R28T/2.8inch_E32R28T_E32N28T_ESP32-32E_Demo_Instructions.pdf#page=4
