/*
 * Every line of code is my tear
 * Every tear is you
 */
#ifndef FCITX5_PANGU_PANGU_H_
#define FCITX5_PANGU_PANGU_H_

#include "rules.h"
#include "tracker.h"

#include <cstdint>
#include <fcitx-config/configuration.h>
#include <fcitx-config/iniparser.h>
#include <fcitx-config/option.h>
#include <fcitx-utils/handlertable.h>
#include <fcitx-utils/i18n.h>
#include <fcitx-utils/key.h>
#include <fcitx/action.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addoninstance.h>
#include <fcitx/addonmanager.h>
#include <fcitx/event.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/instance.h>
#include <memory>
#include <string>
#include <vector>

namespace fcitx {

FCITX_CONFIGURATION(
    PanguConfig,
    Option<bool> enabled{this, "Enabled", _("Enable Pangu"), true};
    Option<std::vector<std::string>> excludedApps{
        this, "ExcludedApps", _("Excluded applications (exact program names)")};
    Option<KeyList> skipKey{this, "SkipKey", _("Skip next commit"), {}};
    Option<KeyList> hotkey{
        this, "Hotkey", _("Toggle Key"), {Key("Control+Shift+space")}};
    Option<bool> typing{this, "Insert space when typing directly",
                        _("Insert space when typing directly"), true};
    Option<bool> typingUsesSurrounding{
        this, "Use surrounding text for directly typed keys",
        _("Also use the application's text when typing directly "
          "(may insert spaces in Vim-like modes)"),
        false};
    Option<bool> formatCommitted{this, "Insert spaces inside committed text",
                                 _("Insert spaces inside committed text"),
                                 true};
    Option<bool> protectStructured{this, "ProtectStructured",
        _("Protect links, paths, Markdown and hashtags"), true};
    Option<bool> letters{this, "Letters", _("Space around letters"), true};
    Option<bool> digits{this, "Digits", _("Space around digits"), true};
    Option<bool> symbols{this, "Symbols", _("Space around ASCII symbols"), true};
    Option<bool> extendedLatin{this, "ExtendedLatin",
        _("Include non-ASCII Latin letters"), false};
    Option<bool> smartQuotes{this, "SmartQuotes",
        _("Space outside paired quotes"), false};
    Option<bool> trailingSemiComma{this, "No space before the trailing comma",
                                   _("No space before the trailing comma"),
                                   true};
    Option<bool> semiBracket{this, "No space between brackets",
                             _("No space between brackets"), true};
    Option<bool> semiQuote{this, "No space between quotes",
                           _("No space between quotes"), true};
    Option<bool> colon{this, "No space before colon and semicolon",
                       _("No space before colon and semicolon"), true};
    Option<bool> endSymbol{this, "No space before end symbol",
                           _("No space before end symbol"), true};)

class PanguState final : public InputContextProperty {
public:
    pangu::ContextTracker tracker;
    bool skipNext = false;

    // The last key press that reached the client unhandled, used to recognize
    // the copy Fcitx re-forwards for clients with KeyEventOrderFix.
    bool hasPassedKey = false;
    Key passedKey;
    int passedKeyTime = 0;

    // A character that reached the client as a key during the current key
    // event; if Fcitx also commits it (custom XKB layout), do not count it
    // twice.
    char32_t passedChar = 0;

    // Key code whose press we replaced by a commit; its release is swallowed
    // as well.
    int swallowedKeyCode = 0;

    void resetTransient() {
        hasPassedKey = false;
        passedKey = Key();
        passedChar = 0;
    }

    void reset() {
        tracker.reset();
        resetTransient();
        skipNext = false;
    }
};

class Pangu final : public AddonInstance {
    class ToggleAction : public Action {
    public:
        explicit ToggleAction(Pangu *parent) : parent_(parent) {}

        std::string shortText(InputContext *) const override {
            return parent_->enabled() ? _("Pangu enabled") : _("Pangu disabled");
        }
        std::string icon(InputContext *) const override {
            return parent_->enabled() ? "fcitx-pangu-active"
                                     : "fcitx-pangu-inactive";
        }

        void activate(InputContext *ic) override {
            parent_->setEnabled(!parent_->enabled(), ic);
        }

    private:
        Pangu *parent_;
    };

public:
    explicit Pangu(Instance *instance);
    ~Pangu() override;

    const Configuration *getConfig() const override { return &config_; }
    void reloadConfig() override;
    void setConfig(const RawConfig &config) override;

    FCITX_ADDON_DEPENDENCY_LOADER(notifications, instance_->addonManager());

    void setEnabled(bool enabled, InputContext *ic);
    bool enabled() const { return *config_.enabled; }

private:
    enum class KeyKind {
        // Does not change the text (modifier / lock keys).
        Ignore,
        // Inserts the character in |ch|.
        Text,
        // Deletes the character before the cursor.
        BackSpace,
        // Deletes the character after the cursor.
        Delete,
        // Anything else: the effect on the text is unknown.
        Unknown,
    };

    static KeyKind classifyKey(const Key &key, char32_t *ch);

    bool shouldFormat(InputContext *ic) const;
    bool spaceForKey(InputContext *ic, const Key &key, char32_t &ch);
    void configChanged();
    pangu::Rules rules() const;

    void handleKeyEvent(KeyEvent &keyEvent);
    void trackPassedKey(InputContext *ic, const Key &key);
    void handleCommitFilter(InputContext *ic, std::string &text);
    void handleSurroundingText(InputContext *ic);
    void commitOwnText(InputContext *ic, const std::string &text);

    PanguState *state(InputContext *ic) { return ic->propertyFor(&factory_); }

    bool committingOwnText_ = false;
    Instance *instance_;
    PanguConfig config_;
    FactoryFor<PanguState> factory_{
        [](InputContext &) { return new PanguState; }};
    std::vector<std::unique_ptr<HandlerTableEntry<EventHandler>>> eventHandlers_;
    ScopedConnection commitFilterConn_;
    ScopedConnection keyEventResultConn_;
    ToggleAction toggleAction_{this};
};

class PanguModuleFactory : public AddonFactory {
    AddonInstance *create(AddonManager *manager) override {
        registerDomain(FCITX_GETTEXT_DOMAIN, FCITX_INSTALL_LOCALEDIR);
        return new Pangu(manager->instance());
    }
};

} // namespace fcitx

#endif // FCITX5_PANGU_PANGU_H_
