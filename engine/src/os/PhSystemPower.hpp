#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <cstdint>
#include <functional>
#include <string>

// What can be asked of the computer's power.
enum class PhPowerAction : uint8_t { ShutDown, Restart, Sleep };

// Whether what is played on this computer may switch it off.
//
// User scope and off by default: a graph is run while it is being made, and a
// project comes from others too. So it is turned on at the computer the show
// runs on, by the person at it: a project cannot, and neither can a remote
// caller (the switch is LocalOnly).
class PH_API PhPowerSettings : public PhSettings {
public:
  bool allowPowerActions = false;
};

// Shuts down, restarts or puts to sleep the computer this runs on.
class PH_API PhSystemPower {
public:
  // Asks the operating system for it. Empty once the system has taken it on,
  // else why it did not. The system may take its time over it, and on Windows
  // Sleep comes back only when the computer wakes: not for a thread that
  // others wait for.
  using Backend = std::function<std::string(PhPowerAction action, bool force)>;

  // PhPowerSettings::allowPowerActions.
  static bool isAllowed();
  // What to say when it is not.
  static std::string notAllowedMessage();

  // As Backend; refused when !isAllowed(). `force` ends the programs that would
  // hold it up, unsaved work and all; without it, such a program (or somebody
  // else logged on) can keep the computer on.
  static std::string perform(PhPowerAction action, bool force = false);

  // What does it in place of the operating system: a test's. Null for the
  // system again.
  static void setBackend(Backend backend);
};
