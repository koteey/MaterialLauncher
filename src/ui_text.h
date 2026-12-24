#pragma once
#include <Arduino.h>
#if defined(CYD)
extern bool russianUi;
const char *uiText(const char *pair);
#define ML_TEXT(en, ru) uiText(en "\0" ru)
#else
#define ML_TEXT(en, ru) en
#endif

// Return a byte boundary after at most n UTF-8 characters.
inline size_t uiOffset(const String &s, size_t n, size_t pos = 0) {
    while (pos < s.length() && n) {
        ++pos;
        while (pos < s.length() && (s[pos] & 0xC0) == 0x80) ++pos;
        --n;
    }
    return pos;
}
inline int uiLength(const String &s) {
    int count = 0;
    for (size_t i = 0; i < s.length(); ++i)
        if ((s[i] & 0xC0) != 0x80) ++count;
    return count;
}
