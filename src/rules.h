/*
 * Character classification and spacing rules.
 *
 * This file is intentionally free of any Fcitx runtime dependency so that the
 * rules can be unit tested in isolation.
 */
#ifndef FCITX5_PANGU_RULES_H_
#define FCITX5_PANGU_RULES_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace fcitx::pangu {

struct Rules {
    // No space before a half-width comma following CJK text.
    bool noSpaceBeforeTrailingComma = true;
    // No space just inside half-width brackets: "(中文)" stays as is.
    bool noSpaceInsideBrackets = true;
    // No space just inside half-width quotes: "\"中文\"" stays as is.
    bool noSpaceInsideQuotes = true;
    // No space before a half-width colon / semicolon following CJK text.
    bool noSpaceBeforeColon = true;
    // No space before '.', '?' and '!' following CJK text.
    bool noSpaceBeforeEndSymbol = true;
    bool letters = true;
    bool digits = true;
    bool symbols = true;
    bool extendedLatin = false;
    bool smartQuotes = false;
    bool protectStructured = true;
};

// Printable ASCII except space (0x21 - 0x7E).
bool isAsciiPrintable(char32_t ch);

// Han ideographs (all extensions), Kana, Hangul, Bopomofo and related
// letter-like CJK characters. CJK punctuation and full-width forms are
// deliberately excluded: they already carry their own visual spacing.
bool isCJK(char32_t ch);

// Whether a space should be inserted between |previous| and |current|.
// A |previous| of 0 means "unknown / start of text" and never needs a space.
bool needSpace(char32_t previous, char32_t current, const Rules &rules);
bool spaceBefore(std::u32string_view text, std::u32string_view before,
                 const Rules &rules);

// Format |text| that is about to be inserted right after |previous|.
// A space is added at the left boundary when needed. If |formatInside| is
// true, spaces are also inserted between characters of |text| itself.
// Nothing is ever appended after the last character of |text|: the caller
// cannot control where the client puts the cursor afterwards.
std::u32string formatInsertion(const std::u32string &text, char32_t previous,
                               const Rules &rules, bool formatInside);
std::u32string formatInsertion(std::u32string_view text,
                               std::u32string_view before, const Rules &rules,
                               bool formatInside);

// Whether |text| contains control characters (newline, tab, ...). Such text
// is most likely pasted / structured content and must not be reformatted.
bool containsControl(const std::u32string &text);

} // namespace fcitx::pangu

#endif // FCITX5_PANGU_RULES_H_
