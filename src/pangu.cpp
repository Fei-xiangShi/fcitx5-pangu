/*
 * Every line of code is my tear
 * Every tear is you
 */
#include "pangu.h"
#include "notifications_public.h"

#include <algorithm>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontext.h>
#include <fcitx/userinterfacemanager.h>

using namespace fcitx;

Pangu::Pangu(Instance *instance) : instance_(instance) {
  instance_->userInterfaceManager().registerAction("pangu", &toggleAction_);
  auto filterKey = [this](KeyEvent &keyEvent) {
    if (!enabled_) {
      return;
    }

    auto *inputContext = keyEvent.inputContext();
    if (!shouldProcessContext(inputContext)) {
      return;
    }

    if (keyEvent.accepted()) {
      return;
    }

    if (keyEvent.origKey().states().test(KeyState::Repeat)) {
      return;
    }

    if (keyEvent.key().states().testAny(KeyStates{
            KeyState::Ctrl, KeyState::Alt, KeyState::Super, KeyState::Super2,
            KeyState::Hyper, KeyState::Hyper2, KeyState::Meta})) {
      return;
    }

    const auto current = Key::keySymToUnicode(keyEvent.key().sym());
    if (!isAscii(current) && !isCJK(current)) {
      return;
    }

    const auto snapshot = getSurroundingSnapshot(inputContext);
    const auto original = utf8::UCS4ToUTF8(current);
    auto formatted = formatText(original, snapshot);
    if (!formatted.changed) {
      return;
    }

    // When only the left boundary needs a space, keep the original key event
    // flowing to the client. Some clients do not refresh surrounding text
    // promptly after commitString(), so committing the key itself would make
    // subsequent keys repeatedly see the same stale CJK boundary.
    if (!formatted.insertedRightSpace) {
      inputContext->commitString(" ");
      return;
    }

    commitFormattedText(inputContext, formatted);
    keyEvent.setForward(false);
    keyEvent.accept();
  };

  eventHandlers_.emplace_back(instance->watchEvent(
      EventType::InputContextKeyEvent, EventWatcherPhase::PostInputMethod,
      [this, filterKey](Event &event) {
        auto &keyEvent = static_cast<KeyEvent &>(event);
        if (keyEvent.isRelease()) {
          return;
        }

        if (keyEvent.key().checkKeyList(config_.hotkey.value())) {
          setEnabled(!enabled_, keyEvent.inputContext());
          if (notifications()) {
            notifications()->call<INotifications::showTip>(
                "fcitx-pangu-toggle", _("Pangu"),
                enabled_ ? "fcitx-pangu-active" : "fcitx-pangu-inactive",
                _("Pangu"),
                enabled_ ? _("Pangu is enabled.") : _("Pangu is disabled."),
                1000);
          }
          keyEvent.filterAndAccept();
          return;
        }

        filterKey(keyEvent);
      }));
  commitFilterConn_ = instance_->connect<Instance::CommitFilter>(
      [this](InputContext *inputContext, std::string &str) {
        if (!enabled_ || str.empty()) {
          return;
        }

        if (!shouldProcessContext(inputContext)) {
          return;
        }

        const auto snapshot = getSurroundingSnapshot(inputContext);
        auto formatted = formatText(str, snapshot);
        str = std::move(formatted.text);
      });

  reloadConfig();
}

bool Pangu::shouldProcessContext(InputContext *ic) const {
  if (!ic) {
    return false;
  }

  const auto capabilities = ic->capabilityFlags();
  if (capabilities.testAny(CapabilityFlag::PasswordOrSensitive)) {
    return false;
  }
  if (capabilities.test(CapabilityFlag::Disable)) {
    return false;
  }
  return true;
}

bool Pangu::isAscii(uint32_t ch) const {
  // Printable ASCII except space. Existing whitespace is intentionally a
  // boundary so formatting remains idempotent.
  return ch >= 0x21 && ch <= 0x7E;
}

bool Pangu::isCJK(uint32_t ch) const {
  return
      // CJK and Kangxi radicals.
      (ch >= 0x2E80 && ch <= 0x2EFF) || (ch >= 0x2F00 && ch <= 0x2FDF) ||
      // Hangul.
      (ch >= 0x1100 && ch <= 0x11FF) || (ch >= 0x3130 && ch <= 0x318F) ||
      (ch >= 0xA960 && ch <= 0xA97F) || (ch >= 0xAC00 && ch <= 0xD7AF) ||
      (ch >= 0xD7B0 && ch <= 0xD7FF) ||
      // Hiragana, Katakana and Bopomofo.
      (ch >= 0x3040 && ch <= 0x30FF) || (ch >= 0x3100 && ch <= 0x312F) ||
      (ch >= 0x31A0 && ch <= 0x31BF) || (ch >= 0x31F0 && ch <= 0x31FF) ||
      (ch >= 0x3200 && ch <= 0x32FF) ||
      // Unified and compatibility ideographs, including extensions A-I.
      (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) ||
      (ch >= 0xF900 && ch <= 0xFAFF) || (ch >= 0x20000 && ch <= 0x2A6DF) ||
      (ch >= 0x2A700 && ch <= 0x2B73F) || (ch >= 0x2B740 && ch <= 0x2B81F) ||
      (ch >= 0x2B820 && ch <= 0x2CEAF) || (ch >= 0x2CEB0 && ch <= 0x2EBEF) ||
      (ch >= 0x2EBF0 && ch <= 0x2EE5F) || (ch >= 0x2F800 && ch <= 0x2FA1F) ||
      (ch >= 0x30000 && ch <= 0x3134F) || (ch >= 0x31350 && ch <= 0x323AF);
}

bool Pangu::needSpace(uint32_t current, uint32_t previous) const {
  const bool currentIsAscii = isAscii(current);
  const bool currentIsCJK = isCJK(current);
  const bool previousIsAscii = isAscii(previous);
  const bool previousIsCJK = isCJK(previous);

  if (!((previousIsAscii && currentIsCJK) ||
        (previousIsCJK && currentIsAscii))) {
    return false;
  }

  if (*config_.trailingSemiComma && (current == ',' || current == ';')) {
    return false;
  }

  if (*config_.semiBracket &&
      ((previous == '(' && currentIsCJK) || (previous == '[' && currentIsCJK) ||
       (previous == '{' && currentIsCJK) || (current == ')' && previousIsCJK) ||
       (current == ']' && previousIsCJK) ||
       (current == '}' && previousIsCJK))) {
    return false;
  }

  if (*config_.semiQuote &&
      ((previous == '"' && currentIsCJK) || (current == '"' && previousIsCJK) ||
       (previous == '\'' && currentIsCJK) ||
       (current == '\'' && previousIsCJK))) {
    return false;
  }

  if (*config_.colon && (current == ':' || current == ';')) {
    return false;
  }

  if (*config_.endSymbol &&
      (current == '.' || current == '?' || current == '!')) {
    return false;
  }

  return true;
}

Pangu::SurroundingSnapshot
Pangu::getSurroundingSnapshot(InputContext *ic) const {
  SurroundingSnapshot snapshot;
  if (!ic) {
    return snapshot;
  }

  if (!ic->capabilityFlags().test(CapabilityFlag::SurroundingText)) {
    return snapshot;
  }

  const auto &surroundingText = ic->surroundingText();
  if (!surroundingText.isValid()) {
    return snapshot;
  }

  const auto &text = surroundingText.text();
  // SurroundingText::setText() already validates UTF-8 and guarantees that
  // cursor/anchor are character offsets within the string.
  const auto charLength = utf8::length(text);
  const auto cursor = static_cast<size_t>(surroundingText.cursor());
  const auto anchor = static_cast<size_t>(surroundingText.anchor());
  const auto replaceBegin = std::min(cursor, anchor);
  const auto replaceEnd = std::max(cursor, anchor);

  // A commit replaces the current selection. Therefore the relevant
  // boundaries are before min(cursor, anchor) and after max(cursor, anchor),
  // rather than always immediately around cursor.
  if (replaceBegin > 0) {
    const auto start = utf8::nextNChar(text.begin(), replaceBegin - 1);
    utf8::getNextChar(start, text.end(), &snapshot.previousChar);
    snapshot.hasPreviousChar = true;
  }

  if (replaceEnd < charLength) {
    const auto start = utf8::nextNChar(text.begin(), replaceEnd);
    utf8::getNextChar(start, text.end(), &snapshot.followingChar);
    snapshot.hasFollowingChar = true;
  }

  return snapshot;
}

Pangu::FormattedText
Pangu::formatText(const std::string &text,
                  const SurroundingSnapshot &snapshot) const {
  FormattedText result;
  const auto length = utf8::lengthValidated(text);
  if (length == utf8::INVALID_LENGTH) {
    result.text = text;
    return result;
  }

  result.text.reserve(text.size() + length + 2);

  size_t index = 0;
  uint32_t previous = 0;
  for (const uint32_t current : utf8::MakeUTF8CharRange(text)) {
    const uint32_t boundary = index == 0 && snapshot.hasPreviousChar
                                  ? snapshot.previousChar
                                  : previous;
    if (needSpace(current, boundary)) {
      result.text.push_back(' ');
      result.cursorAfterCommit++;
      result.changed = true;
    }

    result.text.append(utf8::UCS4ToUTF8(current));
    result.cursorAfterCommit++;
    previous = current;
    index++;
  }

  if (index > 0 && snapshot.hasFollowingChar &&
      needSpace(snapshot.followingChar, previous)) {
    result.text.push_back(' ');
    result.changed = true;
    result.insertedRightSpace = true;
  }

  return result;
}

void Pangu::commitFormattedText(InputContext *ic,
                                const FormattedText &formatted) const {
  if (!formatted.insertedRightSpace) {
    return;
  }

  if (ic->capabilityFlags().test(CapabilityFlag::CommitStringWithCursor)) {
    ic->commitStringWithCursor(formatted.text, formatted.cursorAfterCommit);
    return;
  }

  // This is the same compatibility path used by Fcitx5's pinyin/table
  // engines for paired punctuation on clients without cursor-aware commit.
  ic->commitString(formatted.text);
  ic->forwardKey(Key(FcitxKey_Left));
}

FCITX_ADDON_FACTORY(PanguModuleFactory)
