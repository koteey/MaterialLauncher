#pragma once

#include <cstddef>
#include <cstdint>

namespace firmware_metadata_detail {
constexpr size_t maxNameBytes = 48;
constexpr size_t maxNameChars = 24;
constexpr size_t maxCategories = 24;

inline bool validHex(const char *s, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return s[count] == '\0';
}

inline bool validKey(const char *s) {
    return s && s[0] == 'm' && s[1] == '_' && validHex(s + 2, 16);
}

inline bool validId(const char *s) { return s && validHex(s, 8); }

inline void hexString(uint64_t value, char *out, size_t digits) {
    constexpr char hex[] = "0123456789abcdef";
    out[digits] = '\0';
    while (digits) {
        out[--digits] = hex[value & 15];
        value >>= 4;
    }
}

inline bool makeKey(const char *input, char out[19]) {
    if (!input || !input[0]) return false;
    const char *leaf = input;
    for (const char *p = input; *p; ++p) {
        if (*p == '/' || *p == '\\') leaf = p + 1;
    }
    if (!*leaf) return false;
    if (leaf == input && validKey(leaf)) {
        for (size_t i = 0; i < 19; ++i) out[i] = leaf[i];
        return true;
    }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const char *p = leaf; *p; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash ^= c;
        hash *= UINT64_C(1099511628211);
    }
    out[0] = 'm';
    out[1] = '_';
    hexString(hash, out + 2, 16);
    return true;
}

// Validate UTF-8 rather than allowing corrupt input in the UI/storage.
inline bool validName(const char *s) {
    if (!s || !*s) return false;
    size_t i = 0, chars = 0;
    while (s[i]) {
        unsigned char lead = static_cast<unsigned char>(s[i++]);
        uint32_t cp = lead;
        unsigned rest = 0;
        if (lead < 0x80) {
            if (lead < 0x20 || lead == 0x7f) return false;
        } else if (lead >= 0xc2 && lead <= 0xdf) {
            cp &= 0x1f;
            rest = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            cp &= 0x0f;
            rest = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            cp &= 0x07;
            rest = 3;
        } else return false;
        const unsigned n = rest;
        while (rest--) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if ((c & 0xc0) != 0x80) return false;
            ++i;
            cp = (cp << 6) | (c & 0x3f);
        }
        if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) ||
            (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff)) return false;
        if (i > maxNameBytes || ++chars > maxNameChars) return false;
    }
    return true;
}
}
