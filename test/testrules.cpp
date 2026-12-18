#include "rules.h"

#include <cstdlib>
#include <iostream>
#include <random>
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

void testProperties() {
    std::mt19937 random(4321);
    const std::u32string alphabet = U"中英中文文aZ/1`#~*_﹏\"':é（）+[]，。\\. -";
    for (int round = 0; round < 10000; ++round) {
        Rules rules;
        rules.smartQuotes = round % 2;
        rules.extendedLatin = round % 3;
        std::u32string input;
        for (auto remaining = random() % 60; remaining; --remaining) {
            input += alphabet[random() % alphabet.size()];
        }
        const auto once = formatInsertion(input, 0, rules, true);
        const auto twice = formatInsertion(once, 0, rules, true);
        if (once != twice) {
            expect(false, "idempotence: " + utf8(once) + " => " + utf8(twice));
            return;
        }
        size_t offset = 0;
        for (const auto ch : once) {
            if (offset < input.size() && ch == input[offset]) {
                ++offset;
            } else {
                expect(ch == ' ', "only insert spaces");
            }
        }
        expect(offset == input.size(), "preserve input");
    }
}

int main() {
    testProperties();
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

    expectFormat(U"请看https://例子.com/中文，使用C++开发", 0,
                 U"请看 https://例子.com/中文，使用 C++ 开发");
    expectFormat(U"/home/用户/文档 ~/文档/a ./代码/abc C:\\用户\\文档", 0,
                 U"/home/用户/文档 ~/文档/a ./代码/abc C:\\用户\\文档");
    expectFormat(U"中文**加粗**内容", 0, U"中文 **加粗** 内容");
    expectFormat(U"用`变量A + 变量B`计算", 0, U"用 `变量A + 变量B` 计算");
    expectFormat(U"#中文标签#和#话题#", 0, U"#中文标签# 和 #话题#");
    expectFormat(U"使用C#开发", 0, U"使用 C# 开发");
    expectFormat(U"#中文ABC标签#", 0, U"#中文ABC标签#");
    expectFormat(U"葛\U000e0100A", 0, U"葛\U000e0100 A");
    expectFormat(U"cafe\u0301很好", 0, U"cafe\u0301 很好");
    expectFormat(U"前👩‍💻后", 0, U"前👩‍💻后");
    Rules custom;
    custom.noSpaceBeforeColon = false;
    expectFormat(U"中;文:字,好", 0, U"中 ; 文 : 字, 好", true, custom);
    custom = {};
    custom.noSpaceBeforeTrailingComma = false;
    expectFormat(U"中;文:字,好", 0, U"中; 文: 字 , 好", true, custom);
    custom = {};
    custom.extendedLatin = true;
    expectFormat(U"咖啡café很好ＡＢＣ", 0, U"咖啡 café 很好ＡＢＣ", true, custom);
    custom.smartQuotes = true;
    expectFormat(U"我说\"你好\"啊", 0, U"我说 \"你好\" 啊", true, custom);
    expectFormat(U"中文'ABC'中文", 0, U"中文 'ABC' 中文", true, custom);
    custom.digits = false;
    expectFormat(U"第3章A版", 0, U"第3章 A 版", true, custom);
    custom.letters = false;
    custom.symbols = false;
    expectFormat(U"中文A字é中+文", 0, U"中文A字é中+文", true, custom);
    custom = {};
    custom.protectStructured = false;
    expectFormat(U"/home/用户", 0, U"/home/ 用户", true, custom);
    for (const auto &sample : {U"中文**加粗**内容", U"/home/用户/文档",
                               U"请看https://例子.com/中文", U"#中文标签#",
                               U"咖啡cafe\u0301很好", U"葛\U000e0100A"}) {
        const std::u32string input(sample);
        const auto expected = formatInsertion(input, 0, rules, true);
        expect(formatInsertion(expected, 0, rules, true) == expected,
               "idempotent: " + utf8(input));
        for (size_t split = 1; split < input.size(); ++split) {
            const auto first = formatInsertion(input.substr(0, split), 0, rules, true);
            const auto rest = formatInsertion(input.substr(split), first, rules, true);
            expect(first + rest == expected, "split: " + utf8(input));
        }
    }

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
