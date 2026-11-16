#pragma once

#include <settings/PhSettings.hpp>

// How much the Log panel remembers.
//
// User scope: a machine that logs every frame and one that does not want
// different limits, and neither is a project's decision.
class PhLogSettings : public PhSettings {
public:
  // Entries kept before the oldest are dropped. 0 keeps everything.
  int historyLimit = 10000;
};
