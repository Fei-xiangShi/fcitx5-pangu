#include "rules.h"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace fcitx::pangu;

namespace {

int failures = 0;

std::string utf8(const std::u32string &s) {
    std::string r;
    for (char32_t c : s) {
        if (c < 0x80) {
            r += static_cast<char>(c);
        } else if (c < 0x800) {
            r += static_cast<char>(0xC0 | (c >> 6));
            r += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            r += static_cast<char>(0xE0 | (c >> 12));
            r += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            r += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            r += static_cast<char>(0xF0 | (c >> 18));
            r += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            r += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            r += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return r;
}

void expect(bool cond, const std::string &what) {
    if (!cond) {
        ++failures;
        std::cerr << "FAIL: " << what << std::endl;
    }
}

void expectFormat(const std::u32string &text, char32_t previous,
                  const std::u32string &expected, bool inside = true,
                  const Rules &rules = Rules{}) {
    auto actual = formatInsertion(text, previous, rules, inside);
    expect(actual == expected, "format(\"" + utf8(text) + "\") => \"" +
                                   utf8(actual) + "\", expected \"" +
                                   utf8(expected) + "\"");
}

} // namespace

int main() {
    // Classification.
    for (char32_t c : std::u32string(U"中文한글ひらがなカタカナㄅ々〆〇ｱ𠀀𰀀𲎯")) {
        expect(isCJK(c), "isCJK " + utf8(std::u32string(1, c)));
    }
    for (char32_t c :
         std::u32string(U"a1,.。，「」・゠･　Ａ１é€😀 　・")) {
        expect(!isCJK(c), "!isCJK " + utf8(std::u32string(1, c)));
    }
    expect(isAsciiPrintable(U'!') && isAsciiPrintable(U'~') &&
               !isAsciiPrintable(U' ') && !isAsciiPrintable(0x7F),
           "isAsciiPrintable");

    const Rules rules;
    // Basic boundaries.
    expect(needSpace(U'中', U'a', rules), "CJK -> letter");
    expect(needSpace(U'a', U'中', rules), "letter -> CJK");
    expect(needSpace(U'中', U'1', rules), "CJK -> digit");
    expect(needSpace(U'中', U'(', rules), "CJK -> open bracket");
    expect(needSpace(U'中', U'#', rules), "CJK -> #");
    expect(needSpace(U'%', U'中', rules), "% -> CJK");
    expect(!needSpace(0, U'a', rules), "unknown previous");
    expect(!needSpace(U' ', U'a', rules), "space previous");
    expect(!needSpace(U'中', U' ', rules), "space current");
    expect(!needSpace(U'中', U'文', rules), "CJK CJK");
    expect(!needSpace(U'a', U'b', rules), "ascii ascii");
    expect(!needSpace(U'，', U'a', rules), "fullwidth punct");
    expect(!needSpace(U'a', U'。', rules), "fullwidth punct 2");
    expect(!needSpace(U'Ａ', U'中', rules), "fullwidth letter");
    expect(!needSpace(U'é', U'中', rules), "latin-1 letter");

    // Rule exceptions.
    for (char32_t c : std::u32string(U",;:.?!)]}\"'")) {
        expect(!needSpace(U'中', c, rules),
               "no space before " + utf8(std::u32string(1, c)));
    }
    for (char32_t c : std::u32string(U"([{\"'")) {
        expect(!needSpace(c, U'中', rules),
               "no space after " + utf8(std::u32string(1, c)));
    }
    for (char32_t c : std::u32string(U",;:.?!")) {
        expect(needSpace(c, U'中', rules),
               "space after " + utf8(std::u32string(1, c)));
    }
    Rules off;
    off.noSpaceBeforeTrailingComma = false;
    off.noSpaceInsideBrackets = false;
    off.noSpaceInsideQuotes = false;
    off.noSpaceBeforeColon = false;
    off.noSpaceBeforeEndSymbol = false;
    for (char32_t c : std::u32string(U",;:.?!)]}\"'")) {
        expect(needSpace(U'中', c, off),
               "rule off: space before " + utf8(std::u32string(1, c)));
    }
    for (char32_t c : std::u32string(U"([{\"'")) {
        expect(needSpace(c, U'中', off),
               "rule off: space after " + utf8(std::u32string(1, c)));
    }

    // Formatting.
    expectFormat(U"中文", U'a', U" 中文");
    expectFormat(U"abc", U'文', U" abc");
    expectFormat(U"中文", U'文', U"中文");
    expectFormat(U"中文", 0, U"中文");
    expectFormat(U"iPhone手机", U'用', U" iPhone 手机");
    expectFormat(U"iPhone手机", U'用', U" iPhone手机", false);
    expectFormat(U"用Python写Web应用", 0, U"用 Python 写 Web 应用");
    expectFormat(U"第3章", 0, U"第 3 章");
    expectFormat(U"(中文)", U'a', U"(中文)");
    expectFormat(U" 中文", U'a', U" 中文");
    expectFormat(U"中文 ", U'a', U" 中文 ");
    expectFormat(U"", U'a', U"");
    // Idempotent.
    expectFormat(U" iPhone 手机", U'用', U" iPhone 手机");

    expect(containsControl(U"a\nb"), "control newline");
    expect(containsControl(U"a\tb"), "control tab");
    expect(!containsControl(U"中文 abc"), "no control");

    if (failures) {
        std::cerr << failures << " failures" << std::endl;
        return EXIT_FAILURE;
    }
    std::cout << "testrules OK" << std::endl;
    return EXIT_SUCCESS;
}
