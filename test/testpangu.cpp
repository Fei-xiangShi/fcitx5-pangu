/*
 * End-to-end tests: a real fcitx::Instance loads the built pangu addon, a
 * scripted input method engine (testim) plays the role of Pinyin/Rime, and
 * SimClient emulates an application with a real text buffer.
 *
 * SimClient can mimic the behaviors of the different frontends:
 *  - GTK/Qt over DBus: KeyEventOrderFix + events blocked during key handling,
 *    surrounding text reported before every key event;
 *  - Wayland input-method-v2: no order fix, surrounding reported on change;
 *  - XIM / terminals: no surrounding text at all;
 *  - buggy clients: stale (lagging) surrounding text.
 */
#include "testdir.h"
#include "testim_public.h"

#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/instance.h>

#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace fcitx;

namespace {

int failures = 0;
int checks = 0;
std::string currentTest;

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        ++checks;                                                              \
        const auto &a_ = (actual);                                             \
        const auto &e_ = (expected);                                           \
        if (!(a_ == e_)) {                                                     \
            ++failures;                                                        \
            std::cerr << "FAIL [" << currentTest << "] " << __FILE__ << ":"    \
                      << __LINE__ << "\n  expected: \"" << e_                  \
                      << "\"\n  actual:   \"" << a_ << "\"" << std::endl;      \
        }                                                                      \
    } while (0)

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++checks;                                                              \
        if (!(cond)) {                                                         \
            ++failures;                                                        \
            std::cerr << "FAIL [" << currentTest << "] " << __FILE__ << ":"    \
                      << __LINE__ << " " #cond << std::endl;                   \
        }                                                                      \
    } while (0)

std::u32string toUCS4(const std::string &s) {
    std::u32string r;
    for (auto ch : utf8::MakeUTF8CharRange(s)) {
        r.push_back(ch);
    }
    return r;
}

std::string toUTF8(const std::u32string &s) {
    std::string r;
    for (auto ch : s) {
        r += utf8::UCS4ToUTF8(ch);
    }
    return r;
}

enum class Report {
    // Never reports surrounding text (terminal, XIM, SDL...).
    None,
    // Reports after every change (Wayland text-input-v3, Qt).
    OnChange,
    // Reports the current text right before every key event (GTK).
    BeforeKey,
    // Reports before every key event, but the text lags one change behind.
    LaggingBeforeKey,
    // Only when the test explicitly asks.
    Manual,
};

struct ClientOptions {
    ClientOptions(std::string name, Report report, bool orderFix)
        : name(std::move(name)), report(report), orderFix(orderFix) {}
    std::string name;
    Report report = Report::BeforeKey;
    bool orderFix = true;
    bool cursorCommit = false;
    CapabilityFlags extraFlags{};
};

// ---------------------------------------------------------------------------
// The emulated application.
// ---------------------------------------------------------------------------
class SimClient : public InputContextV2 {
public:
    SimClient(InputContextManager &manager, ClientOptions options)
        : InputContextV2(manager, "simapp"), options_(std::move(options)) {
        created();
        CapabilityFlags flags{CapabilityFlag::Preedit,
                              CapabilityFlag::FormattedPreedit};
        if (options_.report != Report::None) {
            flags |= CapabilityFlag::SurroundingText;
        }
        if (options_.orderFix) {
            flags |= CapabilityFlag::KeyEventOrderFix;
        }
        if (options_.cursorCommit) {
            flags |= CapabilityFlag::CommitStringWithCursor;
        }
        flags |= options_.extraFlags;
        setCapabilityFlags(flags);
        focusIn();
        if (options_.report != Report::None) {
            report();
        }
    }
    ~SimClient() override { destroy(); }

    const char *frontend() const override { return "simclient"; }

    // --- InputContext implementation (what Fcitx sends to the client) ---
    void commitStringImpl(const std::string &text) override {
        commits_.push_back(text);
        insert(toUCS4(text));
    }
    void commitStringWithCursorImpl(const std::string &text,
                                    size_t cursor) override {
        commits_.push_back(text);
        auto u = toUCS4(text);
        insert(u);
        cursor_ -= u.size() - cursor;
        anchor_ = cursor_;
        changed();
    }
    void forwardKeyImpl(const ForwardKeyEvent &key) override {
        if (!key.isRelease()) {
            applyKey(key.rawKey().normalize());
        }
    }
    void deleteSurroundingTextImpl(int offset, unsigned int size) override {
        const long begin = static_cast<long>(cursor_) + offset;
        if (begin < 0 ||
            static_cast<size_t>(begin) + size > buffer_.size()) {
            return;
        }
        buffer_.erase(begin, size);
        cursor_ = anchor_ = begin;
        changed();
    }
    void updatePreeditImpl() override {}

    // --- Application side ---
    // Emulates a physical key press + release going through the frontend.
    // Sends one key event to Fcitx, then lets the "application" handle it
    // if Fcitx did not.
    void sendKey(const Key &key, bool isRelease) {
        if (isRelease) {
            KeyEvent release(this, key, true);
            if (keyEvent(release)) {
                ++swallowedReleases_;
            }
            return;
        }
        if (options_.report == Report::BeforeKey) {
            report();
        } else if (options_.report == Report::LaggingBeforeKey && lagged_) {
            surroundingText().setText(toUTF8(lagged_->first), lagged_->second,
                                      lagged_->second);
            updateSurroundingText();
        }
        bool handled = false;
        {
            std::optional<InputContextEventBlocker> blocker;
            if (options_.orderFix) {
                // The DBus frontend blocks events while processing a key for
                // clients with KeyEventOrderFix.
                blocker.emplace(this);
            }
            KeyEvent event(this, key, false);
            handled = keyEvent(event);
        }
        if (!handled) {
            applyKey(key);
        }
    }

    // Emulates pressing a key, holding the modifiers it needs physically
    // (Fcitx tracks modifier keys itself for XKB translation).
    void press(const Key &plainKey) {
        const Key key = withCode(plainKey);
        std::vector<Key> modifiers;
        if (key.states().test(KeyState::Ctrl)) {
            modifiers.push_back(withCode(Key(FcitxKey_Control_L)));
        }
        if (key.states().test(KeyState::Shift)) {
            modifiers.push_back(withCode(Key(FcitxKey_Shift_L)));
        }
        KeyStates held;
        for (const auto &modifier : modifiers) {
            sendKey(Key(modifier.sym(), held, modifier.code()), false);
            held |= modifier.sym() == FcitxKey_Shift_L ? KeyState::Shift
                                                       : KeyState::Ctrl;
        }
        sendKey(key, false);
        sendKey(key, true);
        for (auto it = modifiers.rbegin(); it != modifiers.rend(); ++it) {
            sendKey(Key(it->sym(), held, it->code()), true);
            held = held.unset(it->sym() == FcitxKey_Shift_L ? KeyState::Shift
                                                            : KeyState::Ctrl);
        }
    }

    void type(const std::string &text) {
        for (auto ch : toUCS4(text)) {
            press(keyFor(ch));
        }
    }

    // Real frontends always send the hardware keycode and Fcitx translates
    // keys through XKB using it, so every key carries its US keycode.
    static int usKeycode(KeySym sym) {
        static const std::map<char32_t, int> table = [] {
            std::map<char32_t, int> t;
            const std::u32string rows[] = {U"1234567890-=", U"qwertyuiop[]",
                                           U"asdfghjkl;'", U"zxcvbnm,./"};
            const int firstCode[] = {10, 24, 38, 52};
            const std::u32string shifted[] = {U"!@#$%^&*()_+", U"QWERTYUIOP{}",
                                              U"ASDFGHJKL:\"", U"ZXCVBNM<>?"};
            for (int r = 0; r < 4; ++r) {
                for (size_t i = 0; i < rows[r].size(); ++i) {
                    t[rows[r][i]] = firstCode[r] + static_cast<int>(i);
                    t[shifted[r][i]] = firstCode[r] + static_cast<int>(i);
                }
            }
            t[U'`'] = t[U'~'] = 49;
            t[U'\\'] = t[U'|'] = 51;
            t[U' '] = 65;
            return t;
        }();
        switch (sym) {
        case FcitxKey_Escape: return 9;
        case FcitxKey_BackSpace: return 22;
        case FcitxKey_Tab: return 23;
        case FcitxKey_Return: return 36;
        case FcitxKey_Control_L: return 37;
        case FcitxKey_Shift_L: return 50;
        case FcitxKey_Shift_R: return 62;
        case FcitxKey_Alt_L: return 64;
        case FcitxKey_Caps_Lock: return 66;
        case FcitxKey_Home: return 110;
        case FcitxKey_Up: return 111;
        case FcitxKey_Left: return 113;
        case FcitxKey_Right: return 114;
        case FcitxKey_End: return 115;
        case FcitxKey_Down: return 116;
        case FcitxKey_Delete: return 119;
        case FcitxKey_F1: return 67;
        case FcitxKey_F2: return 68;
        case FcitxKey_F8: return 74;
        default: break;
        }
        auto it = table.find(Key::keySymToUnicode(sym));
        return it == table.end() ? 0 : it->second;
    }

    static Key withCode(const Key &key) {
        return Key(key.sym(), key.states(), usKeycode(key.sym()));
    }

    static Key keyFor(char32_t ch) {
        auto sym = Key::keySymFromUnicode(ch);
        KeyStates states;
        if ((ch >= 'A' && ch <= 'Z') ||
            std::u32string(U"~!@#$%^&*()_+{}|:\"<>?").find(ch) !=
                std::u32string::npos) {
            states = KeyState::Shift;
        }
        return withCode(Key(sym, states));
    }

    // Mouse click: move the cursor; toolkits reset the input method.
    void click(size_t position) {
        cursor_ = anchor_ = position;
        // The application handles the click synchronously; whatever it
        // reports afterwards reflects it.
        pending_ = lagged_ = std::make_pair(buffer_, cursor_);
        reset();
        if (options_.report != Report::None &&
            options_.report != Report::Manual) {
            report();
        }
    }

    void select(size_t from, size_t to) {
        anchor_ = from;
        cursor_ = to;
        if (options_.report != Report::None &&
            options_.report != Report::Manual) {
            report();
        }
    }

    void setText(const std::string &text) {
        buffer_ = toUCS4(text);
        cursor_ = anchor_ = buffer_.size();
        lagged_.reset();
        if (options_.report != Report::None) {
            report();
        }
    }

    // Application-side paste (not through the input method).
    void pasteByApp(const std::string &text) { insert(toUCS4(text)); }

    void report() {
        surroundingText().setText(toUTF8(buffer_), cursor_, anchor_);
        updateSurroundingText();
    }

    void reportCustom(const std::string &text, unsigned cursor) {
        surroundingText().setText(text, cursor, cursor);
        updateSurroundingText();
    }

    std::string text() const { return toUTF8(buffer_); }
    std::string beforeCursor() const {
        return toUTF8(buffer_.substr(0, cursor_));
    }
    int swallowedReleases() const { return swallowedReleases_; }
    const std::vector<std::string> &commits() const { return commits_; }

private:
    void insert(const std::u32string &text) {
        const size_t begin = std::min(cursor_, anchor_);
        const size_t end = std::max(cursor_, anchor_);
        buffer_.replace(begin, end - begin, text);
        cursor_ = anchor_ = begin + text.size();
        changed();
    }

    void applyKey(const Key &key) {
        if (key.isModifier()) {
            return;
        }
        if (key.states().testAny(KeyStates{KeyState::Ctrl, KeyState::Alt,
                                           KeyState::Super})) {
            return;
        }
        const size_t begin = std::min(cursor_, anchor_);
        const size_t end = std::max(cursor_, anchor_);
        switch (key.sym()) {
        case FcitxKey_BackSpace:
            if (begin != end) {
                buffer_.erase(begin, end - begin);
                cursor_ = anchor_ = begin;
            } else if (cursor_ > 0) {
                buffer_.erase(cursor_ - 1, 1);
                cursor_ = anchor_ = cursor_ - 1;
            }
            changed();
            return;
        case FcitxKey_Delete:
            if (begin != end) {
                buffer_.erase(begin, end - begin);
                cursor_ = anchor_ = begin;
            } else if (cursor_ < buffer_.size()) {
                buffer_.erase(cursor_, 1);
            }
            changed();
            return;
        case FcitxKey_Left:
            cursor_ = anchor_ = begin > 0 ? begin - 1 : 0;
            changed();
            return;
        case FcitxKey_Right:
            cursor_ = anchor_ = std::min(end + 1, buffer_.size());
            changed();
            return;
        case FcitxKey_Home:
            cursor_ = anchor_ = 0;
            changed();
            return;
        case FcitxKey_End:
            cursor_ = anchor_ = buffer_.size();
            changed();
            return;
        case FcitxKey_Return:
            insert(U"\n");
            return;
        case FcitxKey_Escape:
            return;
        default:
            break;
        }
        auto ch = Key::keySymToUnicode(key.sym());
        if (ch >= 0x20) {
            insert(std::u32string(1, ch));
        }
    }

    void changed() {
        if (options_.report == Report::OnChange) {
            report();
        }
        if (options_.report == Report::LaggingBeforeKey) {
            lagged_ = pending_;
            pending_ = std::make_pair(buffer_, cursor_);
        }
    }

    ClientOptions options_;
    std::u32string buffer_;
    size_t cursor_ = 0;
    size_t anchor_ = 0;
    std::optional<std::pair<std::u32string, size_t>> pending_ =
        std::make_pair(std::u32string(), size_t(0));
    std::optional<std::pair<std::u32string, size_t>> lagged_;
    int swallowedReleases_ = 0;
    std::vector<std::string> commits_;
};

// ---------------------------------------------------------------------------
// A scripted Pinyin-like engine.
// ---------------------------------------------------------------------------
struct FakeEngine {
    bool chinese = true;
    std::string preedit;
    // Commits with a cursor inside, like paired punctuation.
    bool pairedQuotes = false;
    std::map<std::string, std::string> dict{
        {"zhong", "中"},      {"wen", "文"},       {"zhongwen", "中文"},
        {"nihao", "你好"},    {"shijie", "世界"},  {"woyong", "我用"},
        {"paizhao", "拍照"},  {"shouji", "手机"},  {"iphoneshouji", "iPhone手机"},
        {"ri", "日本語"},     {"han", "한국어"},   {"di", "第"},
        {"zhang", "章"},      {"daima", "代码\nint main"},
    };

    void handle(KeyEvent &event) {
        if (event.isRelease() || !chinese) {
            return;
        }
        auto key = event.key();
        auto *ic = event.inputContext();
        if (key.states().testAny(KeyStates{KeyState::Ctrl, KeyState::Alt,
                                           KeyState::Super})) {
            return;
        }
        if (key.check(FcitxKey_F1)) {
            // Like Unikey/Hangul: replace text before the cursor.
            ic->deleteSurroundingText(-1, 1);
            event.filterAndAccept();
            return;
        }
        if (key.check(FcitxKey_F2)) {
            ic->forwardKey(Key(FcitxKey_x));
            event.filterAndAccept();
            return;
        }
        if (key.isLAZ() && key.states() == KeyStates()) {
            preedit += static_cast<char>(key.sym());
            event.filterAndAccept();
            return;
        }
        if (preedit.empty()) {
            if (key.check(FcitxKey_comma)) {
                ic->commitString("，");
                event.filterAndAccept();
            } else if (key.check(FcitxKey_period)) {
                ic->commitString("。");
                event.filterAndAccept();
            } else if (pairedQuotes && key.sym() == FcitxKey_quotedbl) {
                ic->commitStringWithCursor("“”", 1);
                event.filterAndAccept();
            }
            return;
        }
        if (key.check(FcitxKey_space)) {
            auto it = dict.find(preedit);
            ic->commitString(it == dict.end() ? preedit : it->second);
            preedit.clear();
            event.filterAndAccept();
        } else if (key.check(FcitxKey_Return)) {
            ic->commitString(preedit);
            preedit.clear();
            event.filterAndAccept();
        } else if (key.check(FcitxKey_BackSpace)) {
            preedit.pop_back();
            event.filterAndAccept();
        } else if (key.check(FcitxKey_Escape)) {
            preedit.clear();
            event.filterAndAccept();
        } else {
            // Anything else commits the preedit and passes the key on,
            // like most engines do.
            auto it = dict.find(preedit);
            ic->commitString(it == dict.end() ? preedit : it->second);
            preedit.clear();
        }
    }
};

FakeEngine engine;
Instance *gInstance = nullptr;

void pinyin(SimClient &c, const std::string &code) {
    engine.chinese = true;
    c.type(code);
    c.press(Key(FcitxKey_space));
}

void english(SimClient &c, const std::string &text) {
    engine.chinese = false;
    c.type(text);
    engine.chinese = true;
}

void setPanguConfig(const std::map<std::string, std::string> &values) {
    auto *pangu = gInstance->addonManager().addon("pangu");
    RawConfig config;
    pangu->getConfig()->save(config);
    for (const auto &[k, v] : values) {
        config.setValueByPath(k, v);
    }
    pangu->setConfig(config);
}

void defaultConfig() {
    setPanguConfig({{"Enabled", "True"}, {"ExcludedApps/0", ""},
                    {"SkipKey/0", ""}, {"Digits", "True"},
                    {"SmartQuotes", "False"}, {"ExtendedLatin", "False"},
                    {"ProtectStructured", "True"},
                    {"Insert space when typing directly", "True"},
                    {"Use surrounding text for directly typed keys", "False"},
                    {"Insert spaces inside committed text", "True"}});
}

std::vector<ClientOptions> allClients() {
    return {
        {"gtk-dbus", Report::BeforeKey, true},
        {"qt-dbus", Report::OnChange, true},
        {"wayland-v2", Report::OnChange, false},
        {"xim", Report::None, false},
        {"terminal-dbus", Report::None, true},
        {"lagging", Report::LaggingBeforeKey, true},
        {"lagging-noorder", Report::LaggingBeforeKey, false},
        {"manual", Report::Manual, false},
    };
}

using Scenario = std::function<void(SimClient &)>;

void runOnAll(const std::string &name, const Scenario &scenario,
              const std::string &expected) {
    for (const auto &options : allClients()) {
        currentTest = name + " @" + options.name;
        defaultConfig();
        engine = FakeEngine{};
        SimClient client(gInstance->inputContextManager(), options);
        scenario(client);
        CHECK_EQ(client.text(), expected);
    }
}

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------
void testBasicTyping() {
    runOnAll("chinese then english",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, "abc");
             },
             "中文 abc");
    runOnAll("english then chinese",
             [](SimClient &c) {
                 english(c, "abc");
                 pinyin(c, "zhongwen");
             },
             "abc 中文");
    runOnAll("mixed sentence",
             [](SimClient &c) {
                 pinyin(c, "woyong");
                 english(c, "iPhone");
                 pinyin(c, "paizhao");
             },
             "我用 iPhone 拍照");
    runOnAll("digits",
             [](SimClient &c) {
                 pinyin(c, "di");
                 english(c, "3");
                 pinyin(c, "zhang");
             },
             "第 3 章");
    runOnAll("user typed space is kept, no double",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, " abc ");
                 pinyin(c, "zhongwen");
             },
             "中文 abc 中文");
    runOnAll("chinese punctuation never spaced",
             [](SimClient &c) {
                 english(c, "abc");
                 c.press(SimClient::keyFor(U','));
                 pinyin(c, "zhongwen");
                 c.press(SimClient::keyFor(U'.'));
             },
             "abc，中文。");
    runOnAll("japanese and korean",
             [](SimClient &c) {
                 pinyin(c, "ri");
                 english(c, "OK");
                 pinyin(c, "han");
             },
             "日本語 OK 한국어");
    runOnAll("raw ascii commit via Return",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 c.type("hello");
                 c.press(Key(FcitxKey_Return));
             },
             "中文 hello");
    runOnAll("engine commits preedit and passes key",
             [](SimClient &c) {
                 c.type("zhongwen");
                 engine.chinese = true;
                 c.press(SimClient::keyFor(U'1'));
             },
             "中文 1");
}

void testRules() {
    runOnAll("no space before comma/period/colon",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, ",");
                 pinyin(c, "zhongwen");
                 english(c, ".");
                 pinyin(c, "zhongwen");
                 english(c, ":");
                 pinyin(c, "zhongwen");
                 english(c, "!");
             },
             "中文, 中文. 中文: 中文!");
    runOnAll("brackets",
             [](SimClient &c) {
                 english(c, "(");
                 pinyin(c, "zhongwen");
                 english(c, ")");
             },
             "(中文)");
    runOnAll("quotes",
             [](SimClient &c) {
                 english(c, "\"");
                 pinyin(c, "zhongwen");
                 english(c, "\"");
             },
             "\"中文\"");
    runOnAll("inside committed text",
             [](SimClient &c) {
                 pinyin(c, "woyong");
                 pinyin(c, "iphoneshouji");
             },
             "我用 iPhone 手机");
    runOnAll("multiline commit is not touched",
             [](SimClient &c) {
                 english(c, "x");
                 pinyin(c, "daima");
             },
             "x代码\nint main");

    currentTest = "inside committed text disabled";
    defaultConfig();
    setPanguConfig({{"Insert spaces inside committed text", "False"}});
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        pinyin(c, "woyong");
        pinyin(c, "iphoneshouji");
        CHECK_EQ(c.text(), "我用 iPhone手机");
    }

    currentTest = "rule options off";
    setPanguConfig({{"No space before the trailing comma", "False"},
                    {"No space before end symbol", "False"}});
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        pinyin(c, "zhongwen");
        english(c, ",");
        pinyin(c, "zhongwen");
        english(c, ".");
        CHECK_EQ(c.text(), "中文 , 中文 .");
    }
    setPanguConfig({{"No space before the trailing comma", "True"},
                    {"No space before end symbol", "True"}});
}

void testEditing() {
    runOnAll("backspace then english",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 c.press(Key(FcitxKey_BackSpace));
                 english(c, "a");
             },
             "中 a");
    runOnAll("backspace through own space",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, "a");
                 c.press(Key(FcitxKey_BackSpace));
                 c.press(Key(FcitxKey_BackSpace));
                 english(c, "b");
             },
             "中文 b");
    runOnAll("backspace typo while typing english",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, "ab");
                 c.press(Key(FcitxKey_BackSpace));
                 c.press(Key(FcitxKey_BackSpace));
                 c.press(Key(FcitxKey_BackSpace));
                 english(c, "c");
             },
             "中文 c");
}

void testMiddleInsertion() {
    for (const auto &options : allClients()) {
        currentTest = "middle insertion @" + options.name;
        defaultConfig();
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(), options);
        english(c, "abcdef");
        c.click(3);
        if (options.report == Report::Manual) {
            c.report();
        }
        pinyin(c, "nihao");
        pinyin(c, "shijie");
        if (options.report == Report::None) {
            CHECK_EQ(c.text(), "abc你好世界def");
        } else {
            CHECK_EQ(c.text(), "abc 你好世界def");
        }
    }
}

void testStaleSurrounding() {
    // Original bug: the client keeps reporting the text before our commit.
    currentTest = "stale report repeated during fast typing";
    defaultConfig();
    engine = FakeEngine{};
    {
        SimClient c(gInstance->inputContextManager(),
                    {"manual", Report::Manual, true});
        c.setText("");
        pinyin(c, "zhongwen");
        // Stale: still the empty text.
        c.reportCustom("", 0);
        english(c, "a");
        c.reportCustom("", 0);
        english(c, "b");
        // Partially caught up.
        c.reportCustom("中文", 2);
        english(c, "c");
        CHECK_EQ(c.text(), "中文 abc");
        // Fully caught up.
        c.report();
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), "中文 abc 中文");
    }

    currentTest = "external change is picked up";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"manual", Report::Manual, true});
        c.setText("");
        pinyin(c, "zhongwen");
        // Application replaced the whole text (e.g. chat message sent and a
        // new draft with ASCII content loaded).
        c.setText("hello");
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), "hello 中文");
    }
}

void testClickAndSurroundingTrust() {
    // After a click the previous character is only known from the
    // application. Typed keys must not use it by default (Vim normal mode).
    currentTest = "click then type (default: no space)";
    defaultConfig();
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        c.setText("中文");
        c.click(2);
        english(c, "j");
        CHECK_EQ(c.text(), "中文j");
    }
    currentTest = "click then commit (uses surrounding)";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        c.setText("hello");
        c.click(5);
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), "hello 中文");
    }
    currentTest = "click then type (opt-in surrounding)";
    setPanguConfig({{"Use surrounding text for directly typed keys", "True"}});
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        c.setText("中文");
        c.click(2);
        english(c, "j");
        CHECK_EQ(c.text(), "中文 j");
    }
    defaultConfig();

    currentTest = "escape (vim) resets";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"wayland", Report::OnChange, false});
        pinyin(c, "zhongwen");
        engine.chinese = false;
        c.press(Key(FcitxKey_Escape));
        english(c, "jj");
        CHECK_EQ(c.text(), "中文jj");
    }
}

void testSelection() {
    currentTest = "selection replaced by commit";
    defaultConfig();
    engine = FakeEngine{};
    SimClient c(gInstance->inputContextManager(),
                {"qt", Report::OnChange, true});
    c.setText("中文xyz");
    c.select(2, 5);
    c.type("hello");
    c.press(Key(FcitxKey_Return));
    CHECK_EQ(c.text(), "中文 hello");
}

void testShortcutsAndModifiers() {
    runOnAll("shift does not reset",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 engine.chinese = false;
                 c.press(Key(FcitxKey_Shift_L));
                 c.press(SimClient::keyFor(U'a'));
                 c.press(SimClient::keyFor(U'B'));
             },
             "中文 aB");
    runOnAll("caps lock preserves the supplied keysym",
             [](SimClient &client) {
                 pinyin(client, "zhongwen");
                 engine.chinese = false;
                 client.press(Key(FcitxKey_Caps_Lock));
                 client.press(Key(FcitxKey_A, KeyState::CapsLock));
                 client.press(Key(FcitxKey_Caps_Lock));
             }, "中文 A");
    runOnAll("shift with caps lock", [](SimClient &client) {
        pinyin(client, "zhongwen");
        engine.chinese = false;
        client.press(Key(FcitxKey_Caps_Lock));
        client.press(Key(FcitxKey_a, KeyStates{KeyState::CapsLock, KeyState::Shift}));
        client.press(Key(FcitxKey_Caps_Lock));
        client.press(SimClient::keyFor(U'B'));
    }, "中文 aB");
    runOnAll("ctrl shortcut resets",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 engine.chinese = false;
                 c.press(Key("Control+z"));
                 c.type("a");
             },
             "中文a");
}

void testOrderAndKeys() {
    currentTest = "wayland: release of swallowed key is swallowed";
    defaultConfig();
    engine = FakeEngine{};
    {
        SimClient c(gInstance->inputContextManager(),
                    {"wayland", Report::OnChange, false});
        pinyin(c, "zhongwen");
        english(c, "a");
        CHECK_EQ(c.text(), "中文 a");
        CHECK_EQ(c.swallowedReleases(), 1);
        CHECK_EQ(c.commits().back(), std::string(" a"));
    }
    currentTest = "dbus: key keeps semantics (re-forwarded), no dup";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::None, true});
        pinyin(c, "zhongwen");
        english(c, "a");
        CHECK_EQ(c.text(), "中文 a");
        CHECK_EQ(c.swallowedReleases(), 0);
        CHECK_EQ(c.commits().back(), std::string(" "));
        // If "a" had been counted twice, two BackSpaces would leave a
        // prediction of "中文 " and the next key would not get a space.
        c.press(Key(FcitxKey_BackSpace));
        c.press(Key(FcitxKey_BackSpace));
        english(c, "b");
        CHECK_EQ(c.text(), "中文 b");
    }
    currentTest = "key repeat";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        pinyin(c, "zhongwen");
        engine.chinese = false;
        c.press(Key(FcitxKey_a));
        c.press(Key(FcitxKey_a, KeyState::Repeat));
        c.press(Key(FcitxKey_a, KeyState::Repeat));
        CHECK_EQ(c.text(), "中文 aaa");
    }
}

void testExcludedFields() {
    for (auto flag : {CapabilityFlag::Password, CapabilityFlag::Sensitive,
                      CapabilityFlag::Url, CapabilityFlag::Email,
                      CapabilityFlag::Digit, CapabilityFlag::Number,
                      CapabilityFlag::Dialable, CapabilityFlag::Date,
                      CapabilityFlag::Time, CapabilityFlag::Disable}) {
        currentTest = "excluded field " + std::to_string(
                                              static_cast<uint64_t>(flag));
        defaultConfig();
        engine = FakeEngine{};
        ClientOptions options{"gtk", Report::BeforeKey, true};
        options.extraFlags = flag;
        SimClient c(gInstance->inputContextManager(), options);
        pinyin(c, "zhongwen");
        english(c, "abc");
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), "中文abc中文");
    }
}

void testToggle() {
    currentTest = "hotkey toggles";
    defaultConfig();
    engine = FakeEngine{};
    SimClient c(gInstance->inputContextManager(),
                {"gtk", Report::BeforeKey, true});
    pinyin(c, "zhongwen");
    c.press(Key("Control+Shift+space"));
    auto *pangu = gInstance->addonManager().addon("pangu");
    CHECK(pangu != nullptr);
    pangu->reloadConfig();
    english(c, "a");
    c.press(Key("Control+Shift+space"));
    // Ctrl resets the prediction; with surrounding the commit still works.
    pinyin(c, "zhongwen");
    CHECK_EQ(c.text(), "中文a 中文");
    pangu->reloadConfig();
    english(c, "x");
    CHECK_EQ(c.text(), "中文a 中文 x");
}

void testPolicies() {
    runOnAll("structured input across direct keys and commits",
             [](SimClient &client) {
                 pinyin(client, "zhongwen");
                 english(client, "https://");
                 pinyin(client, "zhongwen");
                 english(client, ".com/");
                 pinyin(client, "wen");
                 client.commitString("，使用C++开发");
             }, "中文 https://中文.com/文，使用 C++ 开发");
    runOnAll("smart quotes across commits", [](SimClient &client) {
        setPanguConfig({{"SmartQuotes", "True"}});
        pinyin(client, "zhongwen");
        english(client, "\"");
        pinyin(client, "nihao");
        english(client, "\"");
        pinyin(client, "shijie");
    }, "中文 \"你好\" 世界");
    runOnAll("skip only one input method commit", [](SimClient &client) {
        setPanguConfig({{"SkipKey/0", "Control+Shift+F8"}});
        pinyin(client, "zhongwen");
        client.press(Key("Control+Shift+F8"));
        pinyin(client, "iphoneshouji");
        pinyin(client, "iphoneshouji");
    }, "中文iPhone手机 iPhone 手机");
    runOnAll("excluded program", [](SimClient &client) {
        setPanguConfig({{"ExcludedApps/0", "simapp"}});
        pinyin(client, "iphoneshouji");
        english(client, "x");
        setPanguConfig({{"ExcludedApps/0", "sim"}});
        client.reset();
        client.commitString(" 中文A");
    }, "iPhone手机x 中文 A");
    runOnAll("skip survives direct input but not reset", [](SimClient &client) {
        setPanguConfig({{"SkipKey/0", "Control+Shift+F8"}});
        pinyin(client, "zhongwen");
        client.press(Key("Control+Shift+F8"));
        english(client, "x");
        client.commitString("中文A");
        client.press(Key("Control+Shift+F8"));
        client.reset();
        client.commitString(" 中文A");
    }, "中文 x中文A 中文 A");
    runOnAll("independent spacing options", [](SimClient &client) {
        setPanguConfig({{"Digits", "False"}, {"ExtendedLatin", "True"}});
        client.commitString("第3章café中文");
        english(client, "1");
    }, "第3章 café 中文1");
    defaultConfig();
    currentTest = "selection not stale";
    SimClient client(gInstance->inputContextManager(),
                     {"manual", Report::Manual, false});
    client.setText("中");
    client.commitString("A");
    client.select(1, 3);
    client.report();
    client.commitString("文");
    CHECK_EQ(client.text(), "中文");
}

void testPrivacyTransitions() {
    defaultConfig();
    for (const auto flag : {CapabilityFlag::Sensitive, CapabilityFlag::Password}) {
        for (const auto source : {"key", "commit", "forward", "report"}) {
            currentTest = std::string("excluded state: ") + source;
            SimClient client(gInstance->inputContextManager(),
                             {"manual", Report::Manual, false});
            const auto initial = client.capabilityFlags();
            client.commitString("a");
            client.setCapabilityFlags(initial | flag);
            if (std::string_view(source) == "key") {
                english(client, "b");
            } else if (std::string_view(source) == "commit") {
                client.commitString("b");
            } else if (std::string_view(source) == "forward") {
                client.forwardKey(Key(FcitxKey_b));
            } else {
                client.pasteByApp("b");
                client.report();
            }
            client.setCapabilityFlags(initial);
            client.commitString("中文");
            CHECK_EQ(client.text(), "ab中文");
        }
    }
}

void testCursorCommit() {
    currentTest = "commit with cursor inside";
    defaultConfig();
    engine = FakeEngine{};
    engine.pairedQuotes = true;
    ClientOptions options{"android", Report::None, false};
    options.cursorCommit = true;
    SimClient c(gInstance->inputContextManager(), options);
    pinyin(c, "zhongwen");
    c.press(SimClient::keyFor(U'"'));
    english(c, "a");
    CHECK_EQ(c.text(), "中文“a”");
}

void testTypingDisabled() {
    currentTest = "typing path disabled";
    defaultConfig();
    setPanguConfig({{"Insert space when typing directly", "False"}});
    engine = FakeEngine{};
    SimClient c(gInstance->inputContextManager(),
                {"gtk", Report::BeforeKey, true});
    pinyin(c, "zhongwen");
    english(c, "abc");
    pinyin(c, "zhongwen");
    CHECK_EQ(c.text(), "中文abc 中文");
    defaultConfig();
}

void testFocus() {
    currentTest = "focus out resets prediction";
    defaultConfig();
    engine = FakeEngine{};
    SimClient c(gInstance->inputContextManager(),
                {"term", Report::None, true});
    pinyin(c, "zhongwen");
    c.focusOut();
    c.focusIn();
    english(c, "a");
    CHECK_EQ(c.text(), "中文a");
}

void testMultipleContexts() {
    currentTest = "input contexts are independent";
    defaultConfig();
    engine = FakeEngine{};
    SimClient a(gInstance->inputContextManager(),
                {"a", Report::None, true});
    SimClient b(gInstance->inputContextManager(),
                {"b", Report::None, true});
    b.focusOut();
    pinyin(a, "zhongwen");
    a.focusOut();
    b.focusIn();
    english(b, "x");
    CHECK_EQ(b.text(), "x");
    pinyin(b, "zhongwen");
    CHECK_EQ(b.text(), "x 中文");
    // Focus moved away and back: what happened meanwhile is unknown.
    b.focusOut();
    a.focusIn();
    english(a, "y");
    CHECK_EQ(a.text(), "中文y");
}

void testEngineEdits() {
    currentTest = "engine deletes surrounding text";
    defaultConfig();
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"gtk", Report::BeforeKey, true});
        pinyin(c, "zhongwen");
        c.press(Key(FcitxKey_F1));
        CHECK_EQ(c.text(), "中");
        c.type("hello");
        c.press(Key(FcitxKey_Return));
        CHECK_EQ(c.text(), "中 hello");
    }
    currentTest = "engine forwards a key";
    {
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(),
                    {"term", Report::None, true});
        pinyin(c, "zhongwen");
        c.press(Key(FcitxKey_F2));
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), "中文 x 中文");
    }
    currentTest = "engine forward without ordering guarantee";
    {
        engine = FakeEngine{};
        SimClient client(gInstance->inputContextManager(),
                         {"xim", Report::None, false});
        pinyin(client, "zhongwen");
        client.press(Key(FcitxKey_F2));
        pinyin(client, "zhongwen");
        CHECK_EQ(client.text(), "中文x 中文");
    }
}

void testEditingKeys() {
    runOnAll("return resets",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 english(c, "\n");
                 engine.chinese = false;
                 c.press(Key(FcitxKey_Return));
                 english(c, "a");
             },
             "中文\na");
    runOnAll("delete keeps text before cursor",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 engine.chinese = false;
                 c.press(Key(FcitxKey_Delete));
                 english(c, "a");
             },
             "中文 a");
    runOnAll("arrow keys reset (typed keys)",
             [](SimClient &c) {
                 pinyin(c, "zhongwen");
                 engine.chinese = false;
                 c.press(Key(FcitxKey_Left));
                 c.press(Key(FcitxKey_Right));
                 english(c, "a");
             },
             "中文a");
}

void testLongText() {
    currentTest = "long mixed text before selection";
    defaultConfig();
    {
        SimClient client(gInstance->inputContextManager(),
                         {"manual", Report::Manual, false});
        const auto prefix = std::string(100000, 'x') + "𠀀中文";
        client.setText(prefix + "abc末尾");
        client.select(100006, 100003);
        client.report();
        client.commitString("A");
        CHECK_EQ(client.text(), prefix + " A末尾");
    }
    for (auto options : {ClientOptions{"gtk", Report::BeforeKey, true},
                         ClientOptions{"term", Report::None, true}}) {
        currentTest = "long text @" + options.name;
        defaultConfig();
        engine = FakeEngine{};
        SimClient c(gInstance->inputContextManager(), options);
        english(c, std::string(60, 'a'));
        pinyin(c, "zhongwen");
        CHECK_EQ(c.text(), std::string(60, 'a') + " 中文");
        engine.chinese = false;
        for (int i = 0; i < 3 + 40; ++i) {
            c.press(Key(FcitxKey_BackSpace));
        }
        pinyin(c, "zhongwen");
        if (options.report == Report::None) {
            // We cannot know what is left beyond our 32 character window.
            CHECK_EQ(c.text(), std::string(20, 'a') + "中文");
        } else {
            CHECK_EQ(c.text(), std::string(20, 'a') + " 中文");
        }
    }
}

void testWaylandRepeat() {
    currentTest = "wayland: repeated key keeps its release";
    defaultConfig();
    engine = FakeEngine{};
    SimClient c(gInstance->inputContextManager(),
                {"wayland", Report::OnChange, false});
    pinyin(c, "zhongwen");
    engine.chinese = false;
    const Key a = SimClient::keyFor(U'a');
    c.sendKey(a, false);
    c.sendKey(Key(a.sym(), KeyState::Repeat, a.code()), false);
    c.sendKey(a, true);
    CHECK_EQ(c.text(), "中文 aa");
    CHECK_EQ(c.swallowedReleases(), 0);
}

void runAll(Instance *instance) {
    gInstance = instance;
    auto &imManager = instance->inputMethodManager();
    imManager.addEmptyGroup("test");
    imManager.setCurrentGroup("test");
    InputMethodGroup group("test");
    group.inputMethodList().emplace_back("keyboard-us");
    group.inputMethodList().emplace_back("testim");
    group.setDefaultInputMethod("testim");
    imManager.setGroup(std::move(group));

    auto *testim = instance->addonManager().addon("testim");
    FCITX_ASSERT(testim);
    FCITX_ASSERT(instance->addonManager().addon("pangu", true));
    testim->call<ITestIM::setHandler>(
        [](const InputMethodEntry &, KeyEvent &event) {
            engine.handle(event);
        });

    testBasicTyping();
    testRules();
    testEditing();
    testMiddleInsertion();
    testStaleSurrounding();
    testClickAndSurroundingTrust();
    testSelection();
    testShortcutsAndModifiers();
    testOrderAndKeys();
    testExcludedFields();
    testToggle();
    testPolicies();
    testPrivacyTransitions();
    testCursorCommit();
    testTypingDisabled();
    testFocus();
    testMultipleContexts();
    testEngineEdits();
    testEditingKeys();
    testLongText();
    testWaylandRepeat();
}

} // namespace

int main() {
    char home[] = TESTING_BINARY_DIR "/test/profile-XXXXXX";
    if (!mkdtemp(home)) {
        return EXIT_FAILURE;
    }
    const auto addons = TESTING_BINARY_DIR "/src:" +
                        StandardPaths::fcitxPath("addondir").string();
    const auto data = TESTING_BINARY_DIR "/test:" +
                      StandardPaths::fcitxPath("pkgdatadir", "testing").string();
    setenv("SKIP_FCITX_PATH", "1", 1);
    unsetenv("SKIP_FCITX_USER_PATH");
    setenv("FCITX_CONFIG_HOME", home, 1);
    setenv("FCITX_DATA_HOME", home, 1);
    setenv("FCITX_ADDON_DIRS", addons.c_str(), 1);
    setenv("FCITX_DATA_DIRS", data.c_str(), 1);
    setenv("XDG_CONFIG_HOME", home, 1);
    setenv("XDG_DATA_HOME", home, 1);
    if (const char *rule = std::getenv("PANGU_TEST_LOG")) {
        Log::setLogRule(rule);
    } else {
        Log::setLogRule("default=1");
    }

    char arg0[] = "testpangu";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,pangu";
    char *argv[] = {arg0, arg1, arg2};
    Instance instance(FCITX_ARRAY_SIZE(argv), argv);
    instance.addonManager().registerDefaultLoader(nullptr);
    instance.eventDispatcher().schedule([&instance]() {
        runAll(&instance);
        instance.exit();
    });
    instance.exec();
    std::filesystem::remove_all(home);

    std::cout << checks << " checks, " << failures << " failures" << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
