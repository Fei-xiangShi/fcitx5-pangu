#include "tracker.h"

#include <cstdlib>
#include <iostream>
#include <string>

using fcitx::pangu::ContextTracker;

namespace {

int failures = 0;

void expect(bool cond, const char *what, int line) {
    if (!cond) {
        ++failures;
        std::cerr << "FAIL line " << line << ": " << what << std::endl;
    }
}

#define EXPECT(cond) expect((cond), #cond, __LINE__)

void testInsertAndBackspace() {
    ContextTracker t;
    EXPECT(t.lastChar() == 0);
    EXPECT(!t.lastCharTyped());
    t.insert(U"中文");
    EXPECT(t.lastChar() == U'文');
    EXPECT(t.lastCharTyped());
    t.backspace();
    EXPECT(t.lastChar() == U'中');
    t.backspace();
    // Deleted everything we knew about; what is before is unknown.
    EXPECT(t.lastChar() == 0);
    EXPECT(!t.known());
    t.backspace();
    EXPECT(t.lastChar() == 0);
}

void testBackspaceAtStart() {
    ContextTracker t;
    t.surroundingUpdated(U"", true, false);
    t.insert(U"a");
    t.backspace();
    EXPECT(t.known());
    EXPECT(t.lastChar() == 0);
    t.backspace();
    EXPECT(t.known());
}

void testConfirmAndStale() {
    ContextTracker t;
    t.surroundingUpdated(U"hello", true, false);
    EXPECT(t.lastChar() == U'o');
    EXPECT(!t.lastCharTyped());
    t.insert(U" 中文");
    EXPECT(t.lastChar() == U'文');
    EXPECT(t.lastCharTyped());
    // Stale report (before the commit).
    t.surroundingUpdated(U"hello", true, false);
    EXPECT(t.lastChar() == U'文');
    EXPECT(t.lastCharTyped());
    t.insert(U" a");
    // Partially caught up report.
    t.surroundingUpdated(U"hello 中文", true, false);
    EXPECT(t.lastChar() == U'a');
    // Caught up.
    t.surroundingUpdated(U"hello 中文 a", true, false);
    EXPECT(t.lastChar() == U'a');
    EXPECT(t.lastCharTyped());
    EXPECT(t.historySize() == 1);
}

void testExternalChange() {
    ContextTracker t;
    t.surroundingUpdated(U"", true, false);
    t.insert(U"中文");
    // Something else happened: the reported text matches no prediction.
    t.surroundingUpdated(U"xyz", true, false);
    EXPECT(t.lastChar() == U'z');
    EXPECT(!t.lastCharTyped());
}

void testUnanchoredConfirm() {
    ContextTracker t;
    t.insert(U"中文");
    // Longer context from the client that ends with our prediction.
    t.surroundingUpdated(U"前面的中文", false, false);
    EXPECT(t.lastChar() == U'文');
    EXPECT(t.lastCharTyped());
    t.backspace();
    t.backspace();
    // The surrounding gave us more context, so this is still known.
    EXPECT(t.known());
    EXPECT(t.lastChar() == U'的');
    EXPECT(!t.lastCharTyped());
}

void testSelection() {
    ContextTracker t;
    t.surroundingUpdated(U"中文", true, true);
    t.backspace();
    // BackSpace removes the selection only.
    EXPECT(t.lastChar() == U'文');
    t.surroundingUpdated(U"中文", true, true);
    t.insert(U"x");
    EXPECT(t.lastChar() == U'x');
    t.surroundingUpdated(U"中文x", true, false);
    EXPECT(t.lastCharTyped());
}

void testAtStartMismatch() {
    ContextTracker t;
    t.surroundingUpdated(U"", true, false);
    t.insert(U"a");
    // "ba" cannot be the state "a at the start of the text".
    t.surroundingUpdated(U"ba", true, false);
    EXPECT(!t.lastCharTyped());
}

void testSelectionHistory() {
    ContextTracker tracker;
    tracker.surroundingUpdated(U"中", true, false);
    tracker.insert(U" A");
    tracker.surroundingUpdated(U"中", true, true);
    EXPECT(tracker.tail() == U"中");
    tracker.insert(U"文");
    tracker.surroundingUpdated(U"中", true, true);
    EXPECT(tracker.tail() == U"中文");
    tracker.backspace();
    EXPECT(tracker.tail() == U"中");
    EXPECT(!tracker.lastCharTyped());
}

void testClusters() {
    for (const auto &cluster : {U"e\u0301", U"葛\U000e0100", U"👩‍💻", U"🇨🇳",
                                U"👍🏽", U"1️⃣", U"한"}) {
        ContextTracker tracker;
        tracker.surroundingUpdated(U"中", true, false);
        tracker.insert(cluster);
        tracker.backspace();
        EXPECT(tracker.tail() == U"中");
        EXPECT(!tracker.lastCharTyped());
    }
    ContextTracker tracker;
    tracker.insert(std::u32string(1000000, U'文') + U"A");
    EXPECT(tracker.tail().size() == ContextTracker::TailLimit);
    EXPECT(tracker.lastChar() == U'A');
    EXPECT(tracker.tail().capacity() < 1024);
}

void testLongText() {
    ContextTracker t;
    std::u32string longText(100, U'中');
    t.surroundingUpdated(longText.substr(0, ContextTracker::TailLimit), false,
                         false);
    for (int i = 0; i < 100; ++i) {
        t.insert(U"a");
    }
    EXPECT(t.tail().size() == ContextTracker::TailLimit);
    EXPECT(t.historySize() <= ContextTracker::HistoryLimit);
    // A stale report older than the history window is treated as external.
    t.surroundingUpdated(longText.substr(0, ContextTracker::TailLimit), false,
                         false);
    EXPECT(t.lastChar() == U'中');
}

void testInvalidate() {
    ContextTracker t;
    t.surroundingUpdated(U"abc", true, false);
    t.insert(U"中");
    t.surroundingInvalidated();
    EXPECT(t.lastChar() == U'中');
    // No anchor: a report that matches confirms, others replace.
    t.surroundingUpdated(U"abc中", true, false);
    EXPECT(t.lastCharTyped());
}

} // namespace

int main() {
    testInsertAndBackspace();
    testBackspaceAtStart();
    testConfirmAndStale();
    testExternalChange();
    testUnanchoredConfirm();
    testSelection();
    testSelectionHistory();
    testClusters();
    testAtStartMismatch();
    testLongText();
    testInvalidate();
    if (failures) {
        std::cerr << failures << " failures" << std::endl;
        return EXIT_FAILURE;
    }
    std::cout << "testtracker OK" << std::endl;
    return EXIT_SUCCESS;
}
