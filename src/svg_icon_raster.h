#pragma once
#include <stdint.h>
#include <stddef.h>

namespace FirmwareSvg {
constexpr int Side = 20;
constexpr size_t MaxInput = 8192;
struct Bitmap {
    uint16_t color[Side * Side]; // host RGB565
    uint8_t kind[Side * Side];   // 0 transparent, 1 literal color, 2 theme foreground
};
// A deliberately bounded subset of SVG for small firmware icons.
// Input is mutable, NUL-terminated, and at most MaxInput bytes.
bool rasterize(char *svg, size_t length, Bitmap &out);
}
