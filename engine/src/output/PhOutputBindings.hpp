#pragma once

#include "output/PhOutputBinding.hpp"
#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// Which hardware this machine uses for each output device, and whether it is
// sending at all.
//
// Never committed: which of several capture cards this computer should use is
// true of one computer, and the same project opened elsewhere must be free to
// answer differently. How a device *presents* is not here -- that belongs to
// the show, so it is on the PhOutputResource.
//
// What each screen shows is not here -- that is the output scene, which is a
// project asset, and neither is what kind of device it is -- that is the output
// resource it points at. Nor is there a setting naming which output scene is
// active: a project can hold several profiles and the one you open is the one
// that goes out. Which venue this machine is at is exactly the kind of fact
// this file exists for, and the session already records which scenes are open.
class PH_API PhOutputBindings : public PhSettings {
public:
  // Master switch. Opening a profile to look at it should not have to light up
  // the real projectors, and during a show there has to be one place to stop
  // everything. Per machine, like everything else here.
  bool outputEnabled = true;

  std::vector<PhOutputBinding> bindings;

  void applied() override;

  // The binding for an output resource's asset id, or a default one when the
  // machine has not been told (which is a legitimate answer: whichever device
  // the target finds first).
  PhOutputBinding forTarget(const std::string &resourceId) const;

  // The stored row for a device, created when this machine has not said
  // anything about it yet. For the code that writes; readers use forTarget(),
  // which answers for an unrecorded device without inventing a row for it.
  PhOutputBinding &recordFor(const std::string &resourceId);

  // Forget what this machine was told about a device: back to primary and
  // windowed, and back to having no row at all.
  void forget(const std::string &resourceId);
};
