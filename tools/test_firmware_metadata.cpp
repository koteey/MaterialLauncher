#include "../src/firmware_metadata_detail.h"
#include <cassert>
#include <cstring>
#include <iostream>

using namespace firmware_metadata_detail;

int main() {
    char a[19], b[19];
    assert(makeKey("/Binaries Library/CYD Minesweeper/CYD-v1.0.bin", a));
    assert(makeKey("/favs/cyd-v1.0.BIN", b) && std::strcmp(a,b) == 0);
    assert(makeKey("Q:\\Binaries Library\\CYD-v1.0.bin", b) && std::strcmp(a,b) == 0);
    assert(makeKey(a,b) && std::strcmp(a,b) == 0);
    assert(validKey(a));
    assert(makeKey("/favs/cyd-v1.1.bin", b) && std::strcmp(a,b) != 0);
    assert(makeKey("/favs/cyd-x.bin", b) && std::strcmp(a,b) != 0);
    assert(!makeKey("/",b));
    assert(!makeKey("",b));
    assert(!makeKey(nullptr,b));
    assert(!validKey("m_0"));
    assert(!validId("abc"));
    assert(!validId("../../.."));
    assert(validId("1234abcd"));
    assert(validName("Games"));
    assert(validName(u8"Игры и приложения"));
    assert(validName(u8"Привет 🎮"));
    assert(validName("abcdefghijklmnopqrstuvwx"));
    assert(!validName("abcdefghijklmnopqrstuvwxy"));
    assert(!validName(""));
    assert(!validName("test\nfile"));
    assert(!validName("\x80"));
    assert(!validName("\xed\xa0\x80"));
    assert(!validName("\xf4\x90\x80\x80"));
    assert(!validName("\xf0\x9f"));
    assert(!validName("\xe0\x80\x80"));
    std::cout << "firmware metadata key/name test: 23 checks passed\n";
}
