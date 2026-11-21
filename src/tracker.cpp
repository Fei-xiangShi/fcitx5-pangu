#include "tracker.h"

#include <algorithm>

namespace fcitx::pangu {

void ContextTracker::reset() {
    current_ = State{};
    history_.clear();
    hasSelection_ = false;
}

void ContextTracker::trim(State &state) const {
    if (state.text.size() > TailLimit) {
        state.text.erase(0, state.text.size() - TailLimit);
        state.atStart = false;
    }
    state.typed = std::min(state.typed, state.text.size());
}

void ContextTracker::pushPrediction() {
    if (history_.empty()) {
        // No anchor: there is nothing a report could be compared with.
        return;
    }
    if (!current_.known) {
        // An unknown state cannot be matched; drop the anchor so that the
        // next report is taken as the truth.
        history_.clear();
        return;
    }
    history_.push_back(current_);
    while (history_.size() > HistoryLimit) {
        history_.pop_front();
    }
}

void ContextTracker::insert(const std::u32string &text) {
    if (text.empty()) {
        return;
    }
    if (!current_.known) {
        current_ = State{};
        current_.known = true;
        current_.atStart = false;
    }
    // A non-empty selection is replaced by the inserted text, the text
    // before the selection stays the same.
    hasSelection_ = false;
    current_.text += text;
    current_.typed += text.size();
    trim(current_);
    pushPrediction();
}

void ContextTracker::backspace() {
    if (hasSelection_) {
        // BackSpace removes the selection only.
        hasSelection_ = false;
        pushPrediction();
        return;
    }
    if (!current_.known) {
        return;
    }
    if (current_.text.empty()) {
        if (!current_.atStart) {
            // We deleted a character we never knew about.
            current_ = State{};
        }
        pushPrediction();
        return;
    }
    current_.text.pop_back();
    if (current_.typed > 0) {
        // The removed character is the newest one, i.e. a typed one if any.
        --current_.typed;
    }
    if (current_.text.empty() && !current_.atStart) {
        current_ = State{};
    }
    pushPrediction();
}

void ContextTracker::deleteForward() {
    hasSelection_ = false;
    pushPrediction();
}

bool ContextTracker::matches(const State &reported, const State &predicted) {
    if (!reported.known || !predicted.known) {
        return false;
    }
    const auto &a = reported.text;
    const auto &b = predicted.text;
    const size_t common = std::min(a.size(), b.size());
    // If one side knows it reaches the start of the text, the other side must
    // not contain more characters.
    if ((a.size() > common && predicted.atStart) ||
        (b.size() > common && reported.atStart)) {
        return false;
    }
    return std::equal(a.end() - static_cast<std::ptrdiff_t>(common), a.end(),
                      b.end() - static_cast<std::ptrdiff_t>(common));
}

void ContextTracker::surroundingUpdated(const std::u32string &before,
                                        bool atStart, bool hasSelection) {
    State reported;
    reported.known = true;
    reported.atStart = atStart;
    reported.text = before;
    trim(reported);

    if (!history_.empty()) {
        // Newest first: a report matching the newest prediction confirms it.
        for (size_t i = history_.size(); i-- > 0;) {
            if (!matches(reported, history_[i])) {
                continue;
            }
            if (i + 1 == history_.size()) {
                // Up to date. Keep the typed-ness of the confirmed characters
                // but adopt the (possibly longer) reported context.
                const auto typed = std::min(current_.typed, reported.text.size());
                current_ = reported;
                current_.typed = typed;
                hasSelection_ = hasSelection;
                history_.clear();
                history_.push_back(current_);
            } else {
                // Stale report: the client has not seen our latest changes
                // yet. Forget everything older than the matched state.
                history_.erase(history_.begin(),
                               history_.begin() + static_cast<std::ptrdiff_t>(i));
            }
            return;
        }
    } else if (matches(reported, current_)) {
        const auto typed = std::min(current_.typed, reported.text.size());
        current_ = reported;
        current_.typed = typed;
        hasSelection_ = hasSelection;
        history_.push_back(current_);
        return;
    }

    // Changed behind our back, or nothing to compare with: trust the client.
    current_ = reported;
    current_.typed = 0;
    hasSelection_ = hasSelection;
    history_.clear();
    history_.push_back(current_);
}

void ContextTracker::surroundingInvalidated() {
    // Keep our own prediction, but there is no anchor anymore.
    history_.clear();
    hasSelection_ = false;
}

char32_t ContextTracker::lastChar() const {
    if (!current_.known || current_.text.empty()) {
        return 0;
    }
    return current_.text.back();
}

bool ContextTracker::lastCharTyped() const {
    return current_.known && current_.typed > 0 && !current_.text.empty();
}

} // namespace fcitx::pangu
