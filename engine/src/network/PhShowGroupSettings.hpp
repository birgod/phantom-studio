#pragma once

#include "network/PhShowGroup.hpp"
#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>

// What this machine is in a show that several play: which of them it is called,
// and whether it leads or follows (PhShowGroup).
//
// Of the machine and not of the project, which is the same on all of them. What
// goes out where is the project's: an output device names the machine it is on
// (PhOutputResource::machine).
class PH_API PhShowGroupSettings : public PhSettings {
public:
  std::string machine;
  PhShowRole role = PhShowRole::Off;
  std::string leader;
  int port = PhShowGroup::kDefaultPort;

  // The machines heard from, for a dropdown.
  std::string leaderOptions() const;

  // The name of the credential that is the group's passphrase.
  static constexpr const char *kSecret = "show-group";
};

// What this machine is called: as it was launched (--machine) before what the
// settings say. Empty: it has no name.
PH_API std::string phShowMachineName();
