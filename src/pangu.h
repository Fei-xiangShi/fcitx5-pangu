/*
 * Every line of code is my tear
 * Every tear is you
 */
#ifndef FCITX5_PANGU_PANGU_H_
#define FCITX5_PANGU_PANGU_H_

#include <cstddef>
#include <cstdint>
#include <fcitx-config/iniparser.h>
#include <fcitx-utils/i18n.h>
#include <fcitx/action.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addoninstance.h>
#include <fcitx/addonmanager.h>
#include <fcitx/instance.h>
#include <memory>
#include <string>
#include <vector>

namespace fcitx {

FCITX_CONFIGURATION(
    PanguConfig,
    Option<KeyList> hotkey{
        this, "Hotkey", _("Toggle Key"), {Key("Control+Shift+space")}};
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

class Pangu final : public AddonInstance {
  class ToggleAction : public Action {
  public:
    ToggleAction(Pangu *parent) : parent_(parent) {}

    std::string shortText(InputContext *) const override {
      return parent_->enabled_ ? _("Pangu enabled") : _("Pangu disabled");
    }
    std::string icon(InputContext *) const override {
      return parent_->enabled_ ? "fcitx-pangu-active" : "fcitx-pangu-inactive";
    }

    void activate(InputContext *ic) override {
      parent_->setEnabled(!parent_->enabled_, ic);
    }

  private:
    Pangu *parent_;
  };

public:
  Pangu(Instance *instance);
  const Configuration *getConfig() const override { return &config_; }
  FCITX_ADDON_DEPENDENCY_LOADER(notifications, instance_->addonManager());

  void reloadConfig() override {
    readAsIni(config_, "conf/pangu.conf");
    toggleAction_.setHotkey(config_.hotkey.value());
  }

  void setConfig(const RawConfig &config) override {
    config_.load(config, true);
    safeSaveAsIni(config_, "conf/pangu.conf");
    toggleAction_.setHotkey(config_.hotkey.value());
  }

  void setEnabled(bool enabled, InputContext *ic) {
    if (enabled != enabled_) {
      enabled_ = enabled;
      toggleAction_.update(ic);
    }
  }

private:
  struct SurroundingSnapshot {
    bool hasPreviousChar = false;
    uint32_t previousChar = 0;
    bool hasFollowingChar = false;
    uint32_t followingChar = 0;
  };

  struct FormattedText {
    std::string text;
    size_t cursorAfterCommit = 0;
    bool changed = false;
    bool insertedRightSpace = false;
  };

  bool enabled_ = true;
  Instance *instance_;
  PanguConfig config_;
  std::vector<std::unique_ptr<HandlerTableEntry<EventHandler>>> eventHandlers_;
  ScopedConnection commitFilterConn_;
  ToggleAction toggleAction_{this};

  bool shouldProcessContext(InputContext *ic) const;
  bool isAscii(uint32_t ch) const;
  bool isCJK(uint32_t ch) const;
  bool needSpace(uint32_t current, uint32_t previous) const;
  SurroundingSnapshot getSurroundingSnapshot(InputContext *ic) const;
  FormattedText formatText(const std::string &text,
                           const SurroundingSnapshot &snapshot) const;
  void commitFormattedText(InputContext *ic,
                           const FormattedText &formatted) const;
};

class PanguModuleFactory : public AddonFactory {
  AddonInstance *create(AddonManager *manager) override {
    registerDomain(FCITX_GETTEXT_DOMAIN, FCITX_INSTALL_LOCALEDIR);
    return new Pangu(manager->instance());
  }
};

} // namespace fcitx

#endif // FCITX5_PANGU_PANGU_H_
