#include "rules.h"

namespace fcitx::pangu {

namespace {

constexpr bool inRange(char32_t ch, char32_t first, char32_t last) {
    return ch >= first && ch <= last;
}

} // namespace

bool isAsciiPrintable(char32_t ch) { return ch >= 0x21 && ch <= 0x7E; }

bool isCJK(char32_t ch) {
    if (ch < 0x1100) {
        return false;
    }
    return
        // Hangul Jamo.
        inRange(ch, 0x1100, 0x11FF) ||
        // CJK Radicals Supplement, Kangxi Radicals.
        inRange(ch, 0x2E80, 0x2EFF) || inRange(ch, 0x2F00, 0x2FDF) ||
        // Letter-like characters in CJK Symbols and Punctuation:
        // 々 〆 〇, Hangzhou numerals, 〸 〹 〺 〻.
        inRange(ch, 0x3005, 0x3007) || inRange(ch, 0x3021, 0x3029) ||
        inRange(ch, 0x3038, 0x303B) ||
        // Hiragana.
        inRange(ch, 0x3041, 0x309F) ||
        // Katakana, excluding ゠ (U+30A0) and the middle dot ・ (U+30FB).
        inRange(ch, 0x30A1, 0x30FA) || inRange(ch, 0x30FC, 0x30FF) ||
        // Bopomofo, Hangul Compatibility Jamo.
        inRange(ch, 0x3105, 0x312F) || inRange(ch, 0x3131, 0x318E) ||
        // Bopomofo Extended, Katakana Phonetic Extensions.
        inRange(ch, 0x31A0, 0x31BF) || inRange(ch, 0x31F0, 0x31FF) ||
        // Enclosed CJK Letters and Months.
        inRange(ch, 0x3200, 0x32FF) ||
        // CJK Unified Ideographs Extension A, CJK Unified Ideographs.
        inRange(ch, 0x3400, 0x4DBF) || inRange(ch, 0x4E00, 0x9FFF) ||
        // Hangul Jamo Extended-A, Hangul Syllables, Hangul Jamo Extended-B.
        inRange(ch, 0xA960, 0xA97F) || inRange(ch, 0xAC00, 0xD7AF) ||
        inRange(ch, 0xD7B0, 0xD7FF) ||
        // CJK Compatibility Ideographs.
        inRange(ch, 0xF900, 0xFAFF) ||
        // Halfwidth Katakana (excluding ･ U+FF65) and Halfwidth Hangul.
        inRange(ch, 0xFF66, 0xFF9F) || inRange(ch, 0xFFA0, 0xFFDC) ||
        // Kana Extended-B, Kana Supplement, Kana Extended-A,
        // Small Kana Extension.
        inRange(ch, 0x1AFF0, 0x1B16F) ||
        // Supplementary and Tertiary Ideographic Planes: CJK Unified
        // Ideographs Extension B-J and CJK Compatibility Ideographs
        // Supplement. Both planes are reserved for CJK ideographs.
        inRange(ch, 0x20000, 0x3FFFD);
}

bool needSpace(char32_t previous, char32_t current, const Rules &rules) {
    if (previous == 0 || current == 0) {
        return false;
    }

    const bool previousIsCJK = isCJK(previous);
    const bool currentIsCJK = isCJK(current);

    if (previousIsCJK && isAsciiPrintable(current)) {
        if (rules.noSpaceBeforeTrailingComma &&
            (current == ',' || current == ';')) {
            return false;
        }
        if (rules.noSpaceBeforeColon && (current == ':' || current == ';')) {
            return false;
        }
        if (rules.noSpaceBeforeEndSymbol &&
            (current == '.' || current == '?' || current == '!')) {
            return false;
        }
        if (rules.noSpaceInsideBrackets &&
            (current == ')' || current == ']' || current == '}')) {
            return false;
        }
        if (rules.noSpaceInsideQuotes && (current == '"' || current == '\'')) {
            return false;
        }
        return true;
    }

    if (isAsciiPrintable(previous) && currentIsCJK) {
        if (rules.noSpaceInsideBrackets &&
            (previous == '(' || previous == '[' || previous == '{')) {
            return false;
        }
        if (rules.noSpaceInsideQuotes &&
            (previous == '"' || previous == '\'')) {
            return false;
        }
        return true;
    }

    return false;
}

std::u32string formatInsertion(const std::u32string &text, char32_t previous,
                               const Rules &rules, bool formatInside) {
    std::u32string result;
    result.reserve(text.size() + 4);
    char32_t last = previous;
    bool first = true;
    for (const char32_t ch : text) {
        if ((first || formatInside) && needSpace(last, ch, rules)) {
            result.push_back(U' ');
        }
        result.push_back(ch);
        last = ch;
        first = false;
    }
    return result;
}

bool containsControl(const std::u32string &text) {
    for (const char32_t ch : text) {
        if (ch < 0x20 || inRange(ch, 0x7F, 0x9F) || ch == 0x2028 ||
            ch == 0x2029) {
            return true;
        }
    }
    return false;
}

} // namespace fcitx::pangu
