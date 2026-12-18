#include "rules.h"

#include <array>
#include <unicode/uchar.h>
#include <unicode/uscript.h>

namespace fcitx::pangu {

namespace {

constexpr bool inRange(char32_t ch, char32_t first, char32_t last) {
    return ch >= first && ch <= last;
}

bool asciiLetter(char32_t ch) {
    return inRange(ch, U'a', U'z') || inRange(ch, U'A', U'Z');
}

bool eligible(char32_t ch, const Rules &rules) {
    if (asciiLetter(ch)) {
        return rules.letters;
    }
    if (inRange(ch, U'0', U'9')) {
        return rules.digits;
    }
    if (isAsciiPrintable(ch)) {
        return rules.symbols;
    }
    return rules.letters && rules.extendedLatin && ch > 127 &&
           !inRange(ch, 0xff01, 0xff5e) && u_isalpha(ch) &&
           u_getIntPropertyValue(ch, UCHAR_SCRIPT) == USCRIPT_LATIN;
}

bool extendsBase(char32_t ch) {
    return ch >= 0x300 && ch != 0x20e3 &&
           u_hasBinaryProperty(ch, UCHAR_GRAPHEME_EXTEND);
}

using View = std::u32string_view;

bool tokenEnd(char32_t ch) {
    return u_isUWhiteSpace(ch) ||
           View(U"，。！？；：、（）【】《》「」“”‘’\"'<>`)]}").find(ch) != View::npos;
}

bool pathStart(View text, size_t index) {
    const auto rest = text.substr(index);
    const auto prev = index ? text[index - 1] : 0;
    if (rest.substr(0, 3) == U"://" && index && asciiLetter(prev)) {
        return true;
    }
    if (rest.size() >= 3 && asciiLetter(rest[0]) && rest[1] == ':' &&
        (rest[2] == '\\' || rest[2] == '/')) {
        return true;
    }
    if (rest[0] == '/' && (asciiLetter(prev) || inRange(prev, '0', '9'))) {
        return true;
    }
    if (index && !isCJK(prev) && !tokenEnd(prev) &&
        View(U"([=:").find(prev) == View::npos) {
        return false;
    }
    return rest[0] == '/' || rest.substr(0, 2) == U"~/" ||
           rest.substr(0, 2) == U"./" || rest.substr(0, 3) == U"../" ||
           rest.substr(0, 2) == U"\\\\" || rest.substr(0, 4) == U"www.";
}

class BoundaryScanner {
public:
    explicit BoundaryScanner(const Rules &rules) : rules_(rules) {}

    bool next(View text, size_t index) {
        const auto ch = text[index];
        const auto previous = index ? text[index - 1] : 0;
        const auto base = base_;
        const bool combining = extendsBase(ch);
        if (!combining) {
            base_ = ch;
        }
        if (rules_.protectStructured && protectedEdge(text, index, previous)) {
            return false;
        }
        if (rules_.smartQuotes && rules_.noSpaceInsideQuotes && rules_.symbols) {
            if (ch == '\'' || ch == '"') {
                if (ch == '\'' && asciiLetter(previous) && index + 1 < text.size() &&
                    asciiLetter(text[index + 1])) {
                    return false;
                }
                auto &open = quoted_[ch == '"'];
                open = !open;
                return open && isCJK(base);
            }
            if (previous == '\'' || previous == '"') {
                return !quoted_[previous == '"'] && isCJK(ch);
            }
        }
        return !combining && needSpace(base, ch, rules_);
    }

private:
    bool protectedEdge(View text, size_t index, char32_t previous) {
        const auto ch = text[index];
        if (ch == '`') {
            const bool inside = code_;
            if (previous != ch) {
                code_ = !code_;
            }
            token_ = false;
            hashtag_ = false;
            return inside;
        }
        if (code_) {
            return true;
        }
        if (token_ && !tokenEnd(ch)) {
            return true;
        }
        token_ = pathStart(text, index);
        if (token_) {
            hashtag_ = false;
            return false;
        }
        if (ch == '#') {
            if (!hashtag_ && asciiLetter(previous)) {
                return false;
            }
            if (previous != '#') {
                hashtag_ = !hashtag_;
            }
            return !hashtag_;
        }
        if (hashtag_) {
            hashtag_ = isCJK(ch) || asciiLetter(ch) || inRange(ch, '0', '9') ||
                       ch == '_' || extendsBase(ch);
            if (hashtag_) {
                return true;
            }
        }
        constexpr View markers = U"*_~";
        const auto marker = markers.find(ch);
        if (marker != View::npos) {
            auto &open = markup_[marker];
            if (previous != ch) {
                open = !open;
            }
            return !open;
        }
        const auto left = markers.find(previous);
        return left != View::npos && markup_[left];
    }

    const Rules &rules_;
    char32_t base_ = 0;
    bool token_ = false;
    bool code_ = false;
    bool hashtag_ = false;
    std::array<bool, 2> quoted_{};
    std::array<bool, 3> markup_{};
};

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

    if (previousIsCJK && eligible(current, rules)) {
        if (rules.noSpaceBeforeTrailingComma && current == ',') {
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

    if (currentIsCJK && eligible(previous, rules)) {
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
    return formatInsertion(text, View(&previous, previous ? 1 : 0), rules,
                           formatInside);
}

std::u32string formatInsertion(View text, View before, const Rules &rules,
                               bool formatInside) {
    if (text.empty()) {
        return {};
    }
    if (!formatInside || text.size() == 1) {
        return spaceBefore(text, before, rules) ? U" " + std::u32string(text)
                                                : std::u32string(text);
    }
    std::u32string storage;
    View combined = text;
    if (!before.empty()) {
        storage.reserve(before.size() + text.size());
        storage.append(before).append(text);
        combined = storage;
    }
    BoundaryScanner scanner(rules);
    std::u32string result;
    result.reserve(text.size() + 4);
    for (size_t index = 0; index < combined.size(); ++index) {
        if (scanner.next(combined, index) && index >= before.size()) {
            result.push_back(U' ');
        }
        if (index >= before.size()) {
            result.push_back(combined[index]);
        }
    }
    return result;
}

bool spaceBefore(View text, View before, const Rules &rules) {
    if (text.empty() || before.empty()) {
        return false;
    }
    if (!rules.smartQuotes && !extendsBase(before.back()) &&
        !needSpace(before.back(), text.front(), rules)) {
        return false;
    }
    std::u32string context(before);
    context.append(text.substr(0, 4));
    BoundaryScanner scanner(rules);
    for (size_t index = 0; index < before.size(); ++index) {
        scanner.next(context, index);
    }
    return scanner.next(context, before.size());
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
