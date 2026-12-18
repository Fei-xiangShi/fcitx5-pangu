/*
 * Per input context model of "the text right before the insertion point".
 *
 * Why this exists
 * ---------------
 * Fcitx does not update its copy of the surrounding text when something is
 * committed; it only changes once the client reports back, and clients do so
 * at very different times (GTK: in an idle callback after a commit and right
 * before every key event; Qt: when the widget feels like it; Wayland: when the
 * client sends set_surrounding_text; terminals, XIM, SDL...: never).
 * Reading the surrounding text on every key therefore frequently yields a
 * stale view and leads to duplicated spaces.
 *
 * The tracker keeps its own prediction, built from what passes through the
 * input context (commits, directly typed keys, BackSpace), and uses the
 * surrounding text only to *verify or correct* that prediction:
 *
 *  - every predicted state since the last report is remembered;
 *  - a report equal to the newest prediction confirms it;
 *  - a report equal to an older prediction is a stale report and is ignored;
 *  - any other report means the text changed behind our back (mouse click,
 *    paste from the application, undo, ...) and replaces the prediction.
 *
 * This class has no Fcitx runtime dependency and is unit tested directly.
 */
#ifndef FCITX5_PANGU_TRACKER_H_
#define FCITX5_PANGU_TRACKER_H_

#include <cstddef>
#include <deque>
#include <string>

namespace fcitx::pangu {

class ContextTracker {
public:
    // Number of characters kept before the insertion point.
    static constexpr size_t TailLimit = 32;
    // Number of unconfirmed predictions kept for stale detection.
    static constexpr size_t HistoryLimit = 32;

    // Nothing is known about the text before the insertion point.
    void reset();

    // |text| was inserted at the insertion point (commit or typed key).
    void insert(const std::u32string &text);

    // A BackSpace without modifier reached the client.
    void backspace();

    // A Delete without modifier reached the client: it removes the selection
    // or the character after the cursor, the text before it is unchanged.
    void deleteForward();

    // The client reported its surrounding text. |before| holds (up to
    // TailLimit) characters right before the start of the selection,
    // |atStart| whether |before| reaches the start of the reported text and
    // |hasSelection| whether a non-empty selection is present.
    void surroundingUpdated(const std::u32string &before, bool atStart,
                            bool hasSelection);

    // The client reported that its surrounding text is no longer valid.
    void surroundingInvalidated();

    // Character right before the insertion point, or 0 if unknown or if the
    // insertion point is at the start of the text.
    char32_t lastChar() const;

    // Whether lastChar() was produced through this input context (typed or
    // committed) rather than learned from the client's surrounding text.
    bool lastCharTyped() const;

    // Debug helpers.
    bool known() const { return current_.known; }
    const std::u32string &tail() const { return current_.text; }
    size_t historySize() const { return history_.size(); }

private:
    struct State {
        bool known = false;
        bool atStart = false;
        bool hasSelection = false;
        std::u32string text;
        // How many trailing characters of |text| were produced through this
        // input context.
        size_t typed = 0;
    };

    static bool matches(const State &reported, const State &predicted);
    void trim(State &state) const;
    void pushPrediction();

    State current_;
    // history_.front() is the last state confirmed by the client,
    // history_.back() equals current_. Empty when no report can be trusted to
    // be anchored (e.g. after reset()).
    std::deque<State> history_;
};

} // namespace fcitx::pangu

#endif // FCITX5_PANGU_TRACKER_H_
