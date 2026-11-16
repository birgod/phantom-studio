#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// Which piece of hardware fills an output device's role on this machine.
//
// Everything about *how* a device presents -- which screen, fullscreen or not,
// how large -- belongs to the show and lives on the PhOutputResource, the way
// a mapping file in any other tool carries its own output setup. Taking a
// project to another venue means re-patching it there, which is the accepted
// workflow rather than a fault.
//
// What is left here is the one thing a project genuinely cannot answer: which
// of several identical capture cards or network endpoints this computer should
// use. That question has the same shape for every device kind, which is why one
// struct still covers them all.
struct PhOutputBinding {
  // The output resource's asset id. Not its name: renaming a device must not
  // move the show to another card.
  std::string target;
  // Device selection for targets that address hardware or a network endpoint
  // (a capture card, an interface). Empty means the target's own default.
  std::string deviceId;

  // A target is built from one of these, so telling two apart is how the
  // server knows a live output is now pointed somewhere else.
  bool operator==(const PhOutputBinding &) const = default;
};
