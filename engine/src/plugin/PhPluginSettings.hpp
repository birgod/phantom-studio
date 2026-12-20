#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// Which plugins this project loads. Project scope, Runtime domain: a headless
// run has to end up with the same set as the editor, or a scene that opens in
// one will not open in the other.
//
// An opt-out list, not an opt-in one. Shipping a new plugin would otherwise
// arrive disabled in every project that already exists, and the manifest's
// default_enabled would never be read again.
class PH_API PhPluginSettings : public PhSettings {
public:
  std::vector<std::string> disabled;

  bool isDisabled(const std::string &id) const;

  // Those of a project that is not open, from its file. `project` is its folder
  // or its phantom.toml.
  static PhPluginSettings of(const std::string &project);
};

// The same question, answered for this machine only. Two things need it that
// the project-wide list cannot express: a plugin whose hardware or toolchain is
// missing here (Jetson on a laptop), and a plugin quarantined after it crashed
// the last run.
//
// Not shown as its own row in the settings sidebar -- the Plugins page edits
// both lists, and two near-identical entries would only confuse.
class PH_API PhLocalPluginSettings : public PhSettings {
public:
  // Ids forced off regardless of the project's list.
  std::vector<std::string> disabled;
  // Ids forced on regardless of the project's list.
  std::vector<std::string> enabled;
  // Ids held back because the process died while loading them. Separate from
  // `disabled` so the two read differently in the panel: one is a choice, the
  // other is the editor protecting its own ability to start.
  std::vector<std::string> quarantined;

  // -1 forced off, 1 forced on, 0 no local opinion.
  int overrideFor(const std::string &id) const;
  bool isQuarantined(const std::string &id) const;
};
