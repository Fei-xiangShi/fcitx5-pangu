/*
 * Every line of code is my tear
 * Every tear is you
 */
#include "pangu.h"
#include "notifications_public.h"

#include <algorithm>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/userinterfacemanager.h>
#include <utility>

namespace fcitx {

namespace {

std::u32string toUCS4(const std::string &text) {
    std::u32string result;
    if (utf8::lengthValidated(text) == utf8::INVALID_LENGTH) {
        return result;
    }
    for (const uint32_t ch : utf8::MakeUTF8CharRange(text)) {
        result.push_back(static_cast<char32_t>(ch));
    }
    return result;
}

std::string toUTF8(const std::u32string &text) {
    std::string result;
    for (const char32_t ch : text) {
        result += utf8::UCS4ToUTF8(static_cast<uint32_t>(ch));
    }
    return result;
}

bool isLockOrLevelKey(KeySym sym) {
    switch (sym) {
    case FcitxKey_None:
    case FcitxKey_Caps_Lock:
    case FcitxKey_Shift_Lock:
    case FcitxKey_Num_Lock:
    case FcitxKey_Scroll_Lock:
    case FcitxKey_Mode_switch:
    case FcitxKey_ISO_Level2_Latch:
    case FcitxKey_ISO_Level3_Shift:
    case FcitxKey_ISO_Level3_Latch:
    case FcitxKey_ISO_Level3_Lock:
    case FcitxKey_ISO_Level5_Shift:
    case FcitxKey_ISO_Level5_Latch:
    case FcitxKey_ISO_Level5_Lock:
    case FcitxKey_ISO_Group_Latch:
    case FcitxKey_ISO_Group_Lock:
    case FcitxKey_ISO_Next_Group:
    case FcitxKey_ISO_Prev_Group:
    case FcitxKey_ISO_First_Group:
    case FcitxKey_ISO_Last_Group:
        return true;
    default:
        return false;
    }
}

// RAII guard that marks text committed by ourselves.
class FlagGuard {
public:
    explicit FlagGuard(bool &flag) : flag_(flag) { flag_ = true; }
    ~FlagGuard() { flag_ = false; }
    FlagGuard(const FlagGuard &) = delete;
    FlagGuard &operator=(const FlagGuard &) = delete;

private:
    bool &flag_;
};

} // namespace

Pangu::Pangu(Instance *instance) : instance_(instance) {
    instance_->userInterfaceManager().registerAction("pangu", &toggleAction_);
    instance_->inputContextManager().registerProperty("pangu-state",
                                                      &factory_);

    // Per key-event transient data must not leak into the next key event.
    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod,
        [this](Event &event) {
            auto &keyEvent = static_cast<KeyEvent &>(event);
            state(keyEvent.inputContext())->resetTransient();
        }));

    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PostInputMethod,
        [this](Event &event) {
            handleKeyEvent(static_cast<KeyEvent &>(event));
        }));

    // Keys that reach the client unhandled are typed by the client itself.
    keyEventResultConn_ = instance_->connect<Instance::KeyEventResult>(
        [this](const KeyEvent &keyEvent) {
            if (keyEvent.isRelease() || keyEvent.accepted() ||
                !shouldFormat(keyEvent.inputContext())) {
                return;
            }
            auto *ic = keyEvent.inputContext();
            auto *s = state(ic);
            s->hasPassedKey = true;
            s->passedKey = keyEvent.origKey();
            s->passedKeyTime = keyEvent.time();
            trackPassedKey(ic, keyEvent.key());
        });

    // Keys forwarded by an engine (or re-forwarded by Fcitx itself to keep
    // the order with commits) are typed by the client as well.
    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextForwardKey, EventWatcherPhase::PostInputMethod,
        [this](Event &event) {
            auto &keyEvent = static_cast<ForwardKeyEvent &>(event);
            if (keyEvent.isRelease() || !shouldFormat(keyEvent.inputContext())) {
                return;
            }
            auto *ic = keyEvent.inputContext();
            auto *s = state(ic);
            const auto &raw = keyEvent.rawKey();
            if (s->hasPassedKey && raw.sym() == s->passedKey.sym() &&
                raw.states() == s->passedKey.states() &&
                raw.code() == s->passedKey.code() &&
                keyEvent.time() == s->passedKeyTime) {
                // KeyEventOrderFix re-forward of a key we already counted.
                s->hasPassedKey = false;
                return;
            }
            const auto key = raw.normalize();
            char32_t ch = 0;
            if (ic->capabilityFlags().test(CapabilityFlag::KeyEventOrderFix) &&
                spaceForKey(ic, key, ch)) {
                commitOwnText(ic, " ");
            }
            trackPassedKey(ic, key);
        }));

    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextCommitStringWithCursor,
        EventWatcherPhase::PostInputMethod, [this](Event &event) {
            auto &commitEvent =
                static_cast<CommitStringWithCursorEvent &>(event);
            if (commitEvent.cursor() < utf8::length(commitEvent.text())) {
                // The cursor is placed inside the committed text; we cannot
                // tell what is in front of it anymore.
                state(commitEvent.inputContext())->tracker.reset();
            }
        }));

    // Note: Fcitx does not emit an event for deleteSurroundingText(); engines
    // only use it on clients reporting surrounding text, and the next report
    // is then recognized as a change made behind our back.
    for (const auto type : {EventType::InputContextReset,
                            EventType::InputContextFocusIn,
                            EventType::InputContextFocusOut}) {
        eventHandlers_.emplace_back(instance_->watchEvent(
            type, EventWatcherPhase::PostInputMethod, [this](Event &event) {
                auto &icEvent = static_cast<InputContextEvent &>(event);
                auto *s = state(icEvent.inputContext());
                s->reset();
                if (event.type() == EventType::InputContextFocusOut) {
                    s->swallowedKeyCode = 0;
                }
            }));
    }

    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextCapabilityChanged, EventWatcherPhase::PreInputMethod,
        [this](Event &event) {
            auto *ic = static_cast<CapabilityChangedEvent &>(event).inputContext();
            if (!shouldFormat(ic)) {
                state(ic)->reset();
            }
        }));

    eventHandlers_.emplace_back(instance_->watchEvent(
        EventType::InputContextSurroundingTextUpdated,
        EventWatcherPhase::PostInputMethod, [this](Event &event) {
            auto &icEvent = static_cast<InputContextEvent &>(event);
            handleSurroundingText(icEvent.inputContext());
        }));

    commitFilterConn_ = instance_->connect<Instance::CommitFilter>(
        [this](InputContext *ic, std::string &text) {
            handleCommitFilter(ic, text);
        });

    reloadConfig();
}

Pangu::~Pangu() = default;

void Pangu::reloadConfig() {
    readAsIni(config_, "conf/pangu.conf");
    configChanged();
}

void Pangu::setConfig(const RawConfig &config) {
    config_.load(config, true);
    safeSaveAsIni(config_, "conf/pangu.conf");
    configChanged();
}

void Pangu::configChanged() {
    toggleAction_.setHotkey(config_.hotkey.value());
    instance_->inputContextManager().foreach([this](InputContext *ic) {
        if (!shouldFormat(ic)) {
            state(ic)->reset();
        }
        return true;
    });
}

void Pangu::setEnabled(bool enabled, InputContext *ic) {
    if (enabled == this->enabled()) {
        return;
    }
    config_.enabled.setValue(enabled);
    safeSaveAsIni(config_, "conf/pangu.conf");
    configChanged();
    if (ic) {
        toggleAction_.update(ic);
    }
}

pangu::Rules Pangu::rules() const {
    pangu::Rules rules;
    rules.letters = *config_.letters;
    rules.digits = *config_.digits;
    rules.symbols = *config_.symbols;
    rules.extendedLatin = *config_.extendedLatin;
    rules.smartQuotes = *config_.smartQuotes;
    rules.protectStructured = *config_.protectStructured;
    rules.noSpaceBeforeTrailingComma = *config_.trailingSemiComma;
    rules.noSpaceInsideBrackets = *config_.semiBracket;
    rules.noSpaceInsideQuotes = *config_.semiQuote;
    rules.noSpaceBeforeColon = *config_.colon;
    rules.noSpaceBeforeEndSymbol = *config_.endSymbol;
    return rules;
}

bool Pangu::shouldFormat(InputContext *ic) const {
    if (!ic || !enabled()) {
        return false;
    }
    const auto &excluded = config_.excludedApps.value();
    if (!ic->program().empty() && std::find(excluded.begin(), excluded.end(),
                                            ic->program()) != excluded.end()) {
        return false;
    }
    const auto flags = ic->capabilityFlags();
    return !flags.testAny(CapabilityFlags{
        CapabilityFlag::Password, CapabilityFlag::Sensitive,
        CapabilityFlag::Disable, CapabilityFlag::Url, CapabilityFlag::Email,
        CapabilityFlag::Digit, CapabilityFlag::Number,
        CapabilityFlag::Dialable, CapabilityFlag::Date, CapabilityFlag::Time});
}

Pangu::KeyKind Pangu::classifyKey(const Key &key, char32_t *ch) {
    *ch = 0;
    if (key.isModifier() || isLockOrLevelKey(key.sym())) {
        return KeyKind::Ignore;
    }
    if (key.states().testAny(KeyStates{
            KeyState::Ctrl, KeyState::Alt, KeyState::Super, KeyState::Super2,
            KeyState::Hyper, KeyState::Hyper2, KeyState::Meta})) {
        // Shortcuts: paste, undo, word movement... the effect is unknown.
        return KeyKind::Unknown;
    }
    if (key.sym() == FcitxKey_BackSpace) {
        return KeyKind::BackSpace;
    }
    if (key.sym() == FcitxKey_Delete || key.sym() == FcitxKey_KP_Delete) {
        return KeyKind::Delete;
    }
    const auto unicode = Key::keySymToUnicode(key.sym());
    if (unicode >= 0x20 && unicode != 0x7F &&
        !(unicode >= 0x80 && unicode <= 0x9F)) {
        *ch = static_cast<char32_t>(unicode);
        return KeyKind::Text;
    }
    return KeyKind::Unknown;
}

void Pangu::trackPassedKey(InputContext *ic, const Key &key) {
    auto *s = state(ic);
    char32_t ch = 0;
    switch (classifyKey(key, &ch)) {
    case KeyKind::Ignore:
        break;
    case KeyKind::Text:
        s->tracker.insert(std::u32string(1, ch));
        s->passedChar = ch;
        break;
    case KeyKind::BackSpace:
        s->tracker.backspace();
        break;
    case KeyKind::Delete:
        s->tracker.deleteForward();
        break;
    case KeyKind::Unknown:
        s->tracker.reset();
        break;
    }
}

void Pangu::handleKeyEvent(KeyEvent &keyEvent) {
    auto *ic = keyEvent.inputContext();
    auto *s = state(ic);

    if (keyEvent.isRelease()) {
        // We replaced the press by a commit; the client must not see a
        // dangling release either.
        if (s->swallowedKeyCode != 0 &&
            keyEvent.rawKey().code() == s->swallowedKeyCode) {
            s->swallowedKeyCode = 0;
            keyEvent.filterAndAccept();
        }
        return;
    }

    if (s->swallowedKeyCode != 0 &&
        keyEvent.rawKey().code() == s->swallowedKeyCode) {
        // Another press of the key (auto repeat) is about to reach the
        // client. From now on the client owns this key, so its release must
        // go through, or the client would think the key is still held.
        s->swallowedKeyCode = 0;
    }

    if (keyEvent.accepted()) {
        return;
    }
    if (keyEvent.key().checkKeyList(config_.hotkey.value())) {
        if (keyEvent.rawKey().states().test(KeyState::Repeat)) {
            keyEvent.filterAndAccept();
            return;
        }
        setEnabled(!enabled(), ic);
        if (notifications()) {
            notifications()->call<INotifications::showTip>(
                "fcitx-pangu-toggle", _("Pangu"),
                enabled() ? "fcitx-pangu-active" : "fcitx-pangu-inactive",
                _("Pangu"),
                enabled() ? _("Pangu is enabled.") : _("Pangu is disabled."),
                1000);
        }
        keyEvent.filterAndAccept();
        return;
    }

    if (!shouldFormat(ic)) {
        return;
    }
    if (keyEvent.key().checkKeyList(config_.skipKey.value())) {
        s->skipNext = true;
        keyEvent.filterAndAccept();
        return;
    }
    char32_t ch = 0;
    if (!spaceForKey(ic, keyEvent.key(), ch)) {
        return;
    }

    if (ic->capabilityFlags().test(CapabilityFlag::KeyEventOrderFix)) {
        // Fcitx guarantees that the unhandled key is delivered after our
        // commit (it re-forwards the key), so the key keeps its semantics.
        commitOwnText(ic, " ");
        return;
    }

    // Without ordering guarantees (Wayland input-method-v2, XIM, ...) a
    // commit and an unhandled key travel on different channels and may be
    // reordered by the client. Commit both together instead.
    commitOwnText(ic, " " + utf8::UCS4ToUTF8(static_cast<uint32_t>(ch)));
    keyEvent.filterAndAccept();
    s->swallowedKeyCode = keyEvent.rawKey().code();
}

bool Pangu::spaceForKey(InputContext *ic, const Key &key, char32_t &ch) {
    const auto &tracker = state(ic)->tracker;
    if (!*config_.typing || classifyKey(key, &ch) != KeyKind::Text ||
        (!tracker.lastCharTyped() && !*config_.typingUsesSurrounding)) {
        return false;
    }
    return pangu::spaceBefore(std::u32string_view(&ch, 1), tracker.tail(), rules());
}

void Pangu::handleCommitFilter(InputContext *ic, std::string &text) {
    if (!shouldFormat(ic) || text.empty()) {
        return;
    }
    auto *s = state(ic);
    auto ucs4 = toUCS4(text);
    if (ucs4.empty()) {
        // Not valid UTF-8; Fcitx sanitizes before us, so just be careful.
        s->tracker.reset();
        return;
    }

    if (committingOwnText_) {
        s->tracker.insert(ucs4);
        return;
    }

    // Fcitx may commit the character of a key we already counted as typed
    // (custom XKB layouts); do not count it twice.
    if (s->passedChar != 0 && ucs4.size() == 1 && ucs4[0] == s->passedChar) {
        s->passedChar = 0;
        return;
    }
    s->passedChar = 0;

    if (!std::exchange(s->skipNext, false) && !pangu::containsControl(ucs4)) {
        auto formatted =
            pangu::formatInsertion(ucs4, s->tracker.tail(), rules(),
                                   *config_.formatCommitted);
        if (formatted != ucs4) {
            ucs4 = std::move(formatted);
            text = toUTF8(ucs4);
        }
    }
    s->tracker.insert(ucs4);
}

void Pangu::handleSurroundingText(InputContext *ic) {
    if (!shouldFormat(ic)) {
        return;
    }
    auto *s = state(ic);
    if (!ic->capabilityFlags().test(CapabilityFlag::SurroundingText) ||
        !ic->surroundingText().isValid()) {
        s->tracker.surroundingInvalidated();
        return;
    }

    const auto &surrounding = ic->surroundingText();
    const auto &text = surrounding.text();
    // SurroundingText guarantees valid UTF-8 and in-range offsets.
    const size_t start = std::min(surrounding.cursor(), surrounding.anchor());
    const bool hasSelection = surrounding.cursor() != surrounding.anchor();
    const size_t from = start > pangu::ContextTracker::TailLimit
                            ? start - pangu::ContextTracker::TailLimit
                            : 0;

    std::u32string before;
    before.reserve(start - from);
    const size_t offset = !from || start == text.size()
                              ? from
                              : utf8::ncharByteLength(text.begin(), from);
    const auto suffix = std::string_view(text).substr(offset);
    for (const uint32_t ch : utf8::MakeUTF8CharRange(suffix)) {
        if (before.size() == start - from) {
            break;
        }
        before.push_back(static_cast<char32_t>(ch));
    }
    s->tracker.surroundingUpdated(before, from == 0, hasSelection);
}

void Pangu::commitOwnText(InputContext *ic, const std::string &text) {
    FlagGuard guard(committingOwnText_);
    ic->commitString(text);
}

} // namespace fcitx

FCITX_ADDON_FACTORY(fcitx::PanguModuleFactory)
