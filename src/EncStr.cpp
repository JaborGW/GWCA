// The client's encoded strings: numbers packed into wchar_t "words", and the validator the decoder needs, because
// decoding a malformed string crashes the client. Ported from the original GWCA's UIMgr.cpp.
#include "GWCA_All.h"

#include <cwchar>

namespace {
    constexpr wchar_t TERM_FINAL = 0x0000;
    constexpr wchar_t TERM_INTERMEDIATE = 0x0001;
    constexpr wchar_t CONCAT_CODED = 0x0002;
    constexpr wchar_t CONCAT_LITERAL = 0x0003;
    constexpr wchar_t STRING_CHAR_FIRST = 0x0010;
    constexpr wchar_t WORD_VALUE_BASE = 0x0100;
    constexpr wchar_t WORD_BIT_MORE = 0x8000;
    constexpr uint32_t WORD_VALUE_RANGE = WORD_BIT_MORE - WORD_VALUE_BASE;

    bool IsControl(const wchar_t c) { return c == TERM_FINAL || c == TERM_INTERMEDIATE || c == CONCAT_CODED || c == CONCAT_LITERAL; }
    bool IsParam(const wchar_t c) { return c >= 0x101 && c <= 0x10F; }
    bool IsParamSegment(const wchar_t c) { return c >= 0x10A && c <= 0x10C; }
    bool IsParamLiteral(const wchar_t c) { return c >= 0x107 && c <= 0x109; }
    bool IsParamNumeric(const wchar_t c) { return IsParam(c) && !IsParamLiteral(c) && !IsParamSegment(c); }

    // Literal string characters, terminated with TERM_INTERMEDIATE.
    bool ValidateTerminatedLiteral(const wchar_t*& data, const wchar_t* term)
    {
        while (data < term) {
            if (const wchar_t c = *data++; c < STRING_CHAR_FIRST) {
                return c == TERM_INTERMEDIATE;
            }
        }
        return false;
    }

    // A possibly multi-wchar word.
    bool ValidateSingleWord(const wchar_t*& data, const wchar_t* term)
    {
        wchar_t c;
        do {
            if (data >= term) {
                return false;
            }
            c = *data++;
            if ((c & ~WORD_BIT_MORE) < WORD_VALUE_BASE) {
                return false;
            }
        } while (c & WORD_BIT_MORE);
        return data < term;
    }

    // A word, optionally followed by a second multi-wchar word.
    bool ValidateWord(const wchar_t*& data, const wchar_t* term)
    {
        if (!ValidateSingleWord(data, term)) {
            return false;
        }
        return !(*data & WORD_BIT_MORE) || ValidateSingleWord(data, term);
    }

    bool Validate(const wchar_t*& data, const wchar_t* term)
    {
        bool first = true;
        while (data < term) {
            // The client accepts a string that starts with a control character, but decoding one later crashes, so
            // a control character is required between words and skipped only before the first.
            if (!first) {
                const wchar_t c = *data++;
                if (c == TERM_FINAL) {
                    return data == term;
                }
                if (c == TERM_INTERMEDIATE) {
                    return data < term; // end of a string parameter (we were called recursively)
                }
                if (c == CONCAT_LITERAL) {
                    if (!ValidateTerminatedLiteral(data, term)) {
                        return false;
                    }
                    continue;
                }
            }
            if (!ValidateWord(data, term)) {
                return false;
            }
            while (data < term && !IsControl(*data)) {
                const wchar_t c = *data++;
                if (!IsParam(c)) {
                    continue;
                }
                if (IsParamLiteral(c)) {
                    if (!ValidateTerminatedLiteral(data, term)) return false;
                }
                else if (IsParamSegment(c)) {
                    if (!Validate(data, term)) return false;
                }
                else if (IsParamNumeric(c)) {
                    if (!ValidateSingleWord(data, term)) return false; // fixed length: no terminator
                }
            }
            first = false;
        }
        return false; // ran past the end
    }
}

namespace GW::UI {
    extern "C" bool __cdecl GW_UI_IsValidEncStr(const wchar_t* enc_str) noexcept
    {
        if (!enc_str) {
            return false;
        }
        // The null terminator is part of the encoded string.
        const wchar_t* term = enc_str + wcslen(enc_str) + 1;
        const wchar_t* data = enc_str;
        return Validate(data, term) && data == term;
    }

    extern "C" bool __cdecl GW_UI_UInt32ToEncStr(uint32_t value, wchar_t* buffer, size_t count) noexcept
    {
        // Each wchar_t holds a value in [0, WORD_VALUE_RANGE) offset by WORD_VALUE_BASE; all but the last set WORD_BIT_MORE.
        const auto required = static_cast<int>((value + WORD_VALUE_RANGE - 1) / WORD_VALUE_RANGE);
        if (!buffer || required + 1 > static_cast<int>(count)) {
            return false;
        }
        buffer[required] = 0;
        for (int i = required - 1; i >= 0; --i) {
            buffer[i] = static_cast<wchar_t>(WORD_VALUE_BASE + value % WORD_VALUE_RANGE);
            value /= WORD_VALUE_RANGE;
            if (i != required - 1) {
                buffer[i] |= WORD_BIT_MORE;
            }
        }
        return true;
    }

    extern "C" uint32_t __cdecl GW_UI_EncStrToUInt32(const wchar_t* enc_str) noexcept
    {
        if (!enc_str) {
            return 0;
        }
        uint32_t value = 0;
        do {
            if (*enc_str < WORD_VALUE_BASE) {
                return value; // not a word: stop rather than read past it
            }
            value = value * WORD_VALUE_RANGE + ((*enc_str & ~WORD_BIT_MORE) - WORD_VALUE_BASE);
        } while (*enc_str++ & WORD_BIT_MORE);
        return value;
    }
}
