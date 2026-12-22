#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <map>
#include <string>
#include <vector>

// Which plugins this project uses. Project scope, Runtime domain: a headless
// run has to end up with the same set as the editor, or a scene that opens in
// one will not open in the other.
//
// An opt-in list. Installing a plugin puts it on this machine; a project uses
// it once it is listed here, and the list is what another machine needs to
// open the project (PhPluginServer::missingFor). A listed plugin's
// dependencies come with it without being listed.
class PH_API PhPluginSettings : public PhSettings {
public:
  // What `format` says of a list written now.
  static constexpr int kFormat = 1;

  // The plugins the project uses, by id.
  std::vector<std::string> enabled;
  // The versions of them it needs, by id: a range as a plugin's own
  // dependencies write it (">=0.3, <0.5"). One not here is any version. Asked
  // about before the project opens; what is installed runs all the same.
  std::map<std::string, std::string> versions;
  // Before `enabled` existed every installed plugin ran but these. Read until
  // the project is opened once (PhPluginServer::adoptLegacyProject), which
  // writes `enabled` from what the project is found to use.
  std::vector<std::string> disabled;
  // 0: written before `enabled` existed (or never written); kFormat: `enabled`
  // is the list.
  int format = 0;

  bool isLegacy() const { return format < kFormat; }
  // Whether the project asks for it; a legacy one, whether it did not turn it
  // off.
  bool isEnabled(const std::string &id) const;
  // Empty for any.
  std::string versionOf(const std::string &id) const;

  // Those of a project that is not open, from its file. `project` is its folder
  // or its phantom.toml.
  static PhPluginSettings of(const std::string &project);
  // Into the settings file of a project that is not open, keeping its other
  // sections.
  static bool write(const std::string &project,
                    const PhPluginSettings &settings);
};

// What only this machine says. Two things need it that the project's list
// cannot express: a plugin whose hardware or toolchain is missing here (Jetson
// on a laptop), and a plugin quarantined after it crashed the last run.
//
// Not shown as its own row in the settings sidebar -- the Plugins page edits
// both lists, and two near-identical entries would only confuse.
class PH_API PhLocalPluginSettings : public PhSettings {
public:
  // Ids kept off on this machine, whatever the project uses.
  std::vector<std::string> disabled;
  // Ids held back because the process died while loading them. Separate from
  // `disabled` so the two read differently in the panel: one is a choice, the
  // other is the editor protecting its own ability to start.
  std::vector<std::string> quarantined;

  bool isDisabled(const std::string &id) const;
  bool isQuarantined(const std::string &id) const;
};
