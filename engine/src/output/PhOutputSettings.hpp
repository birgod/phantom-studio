#pragma once

#include "PhApi.hpp"
#include "PhOutputConfig.hpp"
#include "PhSettings.hpp"
#include <vector>

// The outputs a project has: what goes out and how it is laid out. Committed,
// because a show's output arrangement is the same decision for everyone working
// on it, and because a headless run must be able to put pictures on screens
// with no editor involved.
//
// These are the definition, not a record of what is running. An output whose
// scene is closed is not deleted, it is simply unbound until that scene opens.
class PH_API PhOutputSettings : public PhSettings {
public:
  std::vector<PhOutputConfig> outputs;

  void applied() override;
};

// Where this machine's outputs actually go. Never committed: a display index is
// true of one computer, and the same project opened elsewhere must be free to
// answer differently.
class PH_API PhOutputBindings : public PhSettings {
public:
  std::vector<PhOutputBinding> bindings;

  void applied() override;

  // The binding for an output name, or a default one when the machine has not
  // been told (which is a legitimate answer: primary display, windowed).
  PhOutputBinding forOutput(const std::string &name) const;
};
