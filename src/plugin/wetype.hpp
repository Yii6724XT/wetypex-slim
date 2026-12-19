#pragma once
#include "../common/json.hpp"
#include "config.hpp"
#include "settings_store.hpp"
#include "wetype_state.hpp"
#include <fcitx-utils/event.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/instance.h>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace wetypex {

class WeType;

class Word : public fcitx::CandidateWord {
  WeType *engine_;
  unsigned index_;
  uint64_t revision_;

public:
  Word(WeType *e, std::string text, unsigned index, uint64_t revision)
      : fcitx::CandidateWord(fcitx::Text(text)), engine_(e), index_(index),
        revision_(revision) {}
  void select(fcitx::InputContext *ic) const override;
};

class WeType : public fcitx::InputMethodEngineV2 {
  fcitx::Instance *instance_;
  uint64_t nextId_ = 0;
  fcitx::FactoryFor<State> factory_;
  fcitx::Connection xkbStateConnection_;
  std::map<uint64_t, fcitx::TrackableObjectReference<fcitx::InputContext>>
      contexts_;
  pid_t child_ = -1;
  int read_ = -1, write_ = -1;
  std::unique_ptr<fcitx::EventSourceIO> reader_, writer_;
  std::unique_ptr<fcitx::EventSourceTime> timer_;
  std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>
      languageModifierWatcher_;
  bool ready_ = false, failed_ = false, backendUpdates_ = false;
  uint64_t activity_ = 0;
  uint64_t restartAt_ = 0, restartBackoff_ = 250000;
  bool restartNeedsOpen_ = false;
  std::string inbound_, outbound_;
  pid_t syncChild_ = -1;
  std::vector<pid_t> helperPids_;
  bool replayingKeys_ = false;

  int pageSize_ = 5;
  bool vertical_ = false, chinesePunctuation_ = true, networkEnabled_ = true;
  wetype_config::WeTypeConfig config_;
  wire::Json engineSettings_;
  std::optional<IdentityStamp> backendIdentity_;

  // Backend / IPC lifecycle (wetype_backend.cpp)
  void startProcess(const std::vector<std::string> &args);
  void reapHelpers();
  void startSync();
  void stopSync();
  void applyDeviceFunctions();
  bool start();
  void stop();
  void scheduleRestart();
  void fail();
  void invalidateSessions();
  void flush();
  bool send(fcitx::InputContext *ic, const char *op,
            const std::string &key = "", int index = 0, int64_t revision = -1,
            int64_t cursor = -1, const std::string &mapped = {});
  void receive(const std::string &line);
  void replayDeferredKeys(fcitx::InputContext *ic,
                          std::vector<DeferredKey> keys);
  bool handleTimerTick(fcitx::EventSourceTime *source, uint64_t time);

  // Settings / UI presentation (wetype_ui.cpp)
  void reloadSettings();
  void saveNativeConfig();
  bool frontendOnly(const wetype_config::WeTypeConfig &before) const;
  bool inlinePreeditEnabled(fcitx::InputContext *ic) const;
  void refreshPresentation();
  void panel(fcitx::InputContext *ic, State *s);
  void updateCandidates(fcitx::InputContext *ic, State *s);
  void moveHorizontalCandidate(fcitx::CommonCandidateList &list,
                               bool next) const;
  std::string modeDescription(const State *s) const;
  void modeChanged(fcitx::InputContext *ic, State *s, bool notify = true);

  // Input / key handling helpers (wetype_input.cpp)
  State *state(fcitx::InputContext *ic);
  static void setCapsLock(fcitx::InputContext *ic, State *s, bool locked);
  std::string mappedSymbol(State *s, char ascii, bool asciiMode) const;
  bool commitSymbol(fcitx::InputContext *ic, State *s, char ascii,
                    bool asciiMode);
  bool deferUntilCandidates(State *s, fcitx::KeyEvent &event);
  static bool firstCandidateMatchesSpelling(const State *s);
  bool languageSwitchKey(const fcitx::Key &key) const;
  bool compositionShortcutKey(const fcitx::Key &key) const;
  void switchLanguage(fcitx::InputContext *ic, State *s);
  bool selectByKey(fcitx::InputContext *ic, int pageIndex = -1);
  void typeCharacter(fcitx::InputContext *ic, State *s, char character,
                     fcitx::KeyEvent &e);
  bool handleModifierAndShortcuts(fcitx::InputContext *ic, State *s,
                                  const fcitx::Key &key, fcitx::KeySym sym,
                                  fcitx::KeyEvent &e);
  bool handleNavigationKey(fcitx::InputContext *ic, State *s,
                           const fcitx::Key &key, fcitx::KeySym sym,
                           bool keypadOperator, bool address,
                           fcitx::KeyEvent &e);
  bool handleEditingKey(fcitx::InputContext *ic, State *s, fcitx::KeySym sym,
                        fcitx::KeyEvent &e);
  void handleCharacterAndPunctuation(fcitx::InputContext *ic, State *s,
                                     fcitx::KeySym sym, bool keypadOperator,
                                     fcitx::KeyEvent &e);

public:
  explicit WeType(fcitx::Instance *instance);
  ~WeType() override;

  const fcitx::Configuration *getConfig() const override { return &config_; }
  const fcitx::Configuration *
  getConfigForInputMethod(const fcitx::InputMethodEntry &) const override {
    return &config_;
  }
  std::string subMode(const fcitx::InputMethodEntry &,
                      fcitx::InputContext &ic) override;
  std::string subModeIconImpl(const fcitx::InputMethodEntry &,
                              fcitx::InputContext &ic) override;
  std::string subModeLabelImpl(const fcitx::InputMethodEntry &,
                               fcitx::InputContext &ic) override;
  void setConfig(const fcitx::RawConfig &raw) override;
  void setConfigForInputMethod(const fcitx::InputMethodEntry &,
                               const fcitx::RawConfig &raw) override;
  void reloadConfig() override;
  void activate(const fcitx::InputMethodEntry &,
                fcitx::InputContextEvent &e) override;
  void reset(const fcitx::InputMethodEntry &,
             fcitx::InputContextEvent &e) override;
  void deactivate(const fcitx::InputMethodEntry &entry,
                  fcitx::InputContextEvent &e) override;
  void select(fcitx::InputContext *ic, unsigned index, int64_t revision = -1);
  void keyEvent(const fcitx::InputMethodEntry &, fcitx::KeyEvent &e) override;
};

} // namespace wetypex
