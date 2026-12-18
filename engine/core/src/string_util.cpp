#include "spes/core/string_util.h"

#include <cstdarg>
#include <cstdio>

namespace spes {

bool isValidUtf8(std::string_view text) {
    usize i = 0;
    const usize size = text.size();

    while (i < size) {
        const u8 lead = static_cast<u8>(text[i]);
        if (lead < 0x80) {
            ++i;
            continue;
        }

        usize length = 0;
        u32 codePoint = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            codePoint = lead & 0x1Fu;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            codePoint = lead & 0x0Fu;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            codePoint = lead & 0x07u;
        } else {
            return false;  // continuation byte in lead position, 0xC0/0xC1, or 0xF5 and above
        }

        if (i + length > size) {
            return false;
        }
        for (usize k = 1; k < length; ++k) {
            const u8 continuation = static_cast<u8>(text[i + k]);
            if ((continuation & 0xC0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (continuation & 0x3Fu);
        }

        if (length == 3 && (codePoint < 0x800 || (codePoint >= 0xD800 && codePoint <= 0xDFFF))) {
            return false;  // overlong, or a UTF-16 surrogate
        }
        if (length == 4 && (codePoint < 0x10000 || codePoint > 0x10FFFF)) {
            return false;  // overlong, or beyond the Unicode range
        }
        i += length;
    }
    return true;
}

usize formatInto(char* buffer, usize capacity, const char* format, ...) {
    va_list args;
    va_start(args, format);
    const int needed = std::vsnprintf(buffer, capacity, format, args);
    va_end(args);

    if (needed < 0) {
        if (capacity > 0) {
            buffer[0] = '\0';
        }
        return 0;
    }
    return static_cast<usize>(needed);
}

}  // namespace spes
