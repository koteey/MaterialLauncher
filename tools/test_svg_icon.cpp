#include "../src/svg_icon_raster.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <random>
#include <vector>
using namespace FirmwareSvg;
bool check(std::string s, Bitmap &out){std::vector<char> b(s.begin(),s.end());b.push_back(0);auto old=b;bool ok=rasterize(b.data(),s.size(),out);assert(b==old);return ok;}
int main(){
    Bitmap b{};
    assert(check("<svg viewBox='0 0 24 24'><path fill='#f00' d='M1 1H23V23H1Z'/></svg>",b));
    assert(b.kind[10*Side+10]==1&&b.color[10*Side+10]==0xf800);
    assert(b.kind[0]==0);
    assert(check("<svg viewBox='0 0 24 24'><path fill='currentColor' d='M1 1H23V23H1Z M6 6V18H18V6Z'/></svg>",b));
    assert(b.kind[10*Side+10]==0);assert(b.kind[3*Side+3]==2);
    assert(check("<svg viewBox='0 0 24 24'><g fill='none' stroke='#0f0' stroke-width='2'><circle cx='12' cy='12' r='8'/></g></svg>",b));
    assert(b.kind[10*Side+10]==0);assert(b.kind[4*Side+10]>0);
    assert(check("<svg viewBox='0 0 24 24'><path d='M2 12 C2 2 22 2 22 12 S2 22 2 12 Z'/></svg>",b));
    assert(b.kind[10*Side+10]==2);
    assert(check("<svg viewBox='0 0 24 24'><path fill='none' stroke='currentColor' stroke-width='2' d='M2 12 A10 10 0 1 1 22 12 A10 10 0 1 1 2 12'/></svg>",b));
    assert(b.kind[10*Side+10]==0);
    assert(check("<svg width='24px' height='24px'><rect width='12' height='12' style='fill:#123456'/><ellipse cx='14' cy='14' rx='4' ry='5'/><polygon points='2 14,10 22,2 22'/></svg>",b));
    assert(!check("<svg viewBox='0 0 24 24'><path transform='scale(2)' d='M1 1H23V23H1Z'/></svg>",b));
    assert(!check("<svg viewBox='0 0 24 24'><image href='http://x'/></svg>",b));
    assert(!check("<svg viewBox='0 0 24 24'><path fill='url(http://x)' d='M1 1H23V23H1Z'/></svg>",b));
    assert(!check("<svg viewBox='0 0 24 24'><path d='M1 1X20 20'/></svg>",b));
    assert(!check("<svg viewBox='0 0 24 24'><path d='M1 1H23V23H1Z'",b));
    assert(!check("<svg viewBox='0 0 24 24'><path d='M1 1A1e-40 1e-40 0 0 1 2 2'/></svg>",b));
    assert(!check(std::string(MaxInput+1,'x'),b));
    std::string seed="<svg viewBox='0 0 24 24'><path fill='#ff0' d='M1 1H23V23H1Z'/></svg>";
    std::mt19937 rng(113);
    for(int j=0;j<10000;++j){std::string x=seed;for(int k=0;k<4;++k)x[rng()%x.size()]=char(1+rng()%126);check(x,b);}
    puts("SVG raster tests PASS: solid fill, winding holes, stroke, cubic, arcs, shapes/style, malformed/unsafe, 10k mutated inputs");
}
