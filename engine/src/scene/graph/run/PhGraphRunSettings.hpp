#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

// How the project's workflows run.
class PH_API PhGraphRunSettings : public PhSettings {
public:
  // Runs at once; the rest wait their turn. They mostly wait for an answer
  // from outside, so this is about what they ask, not about processors.
  int concurrentRuns = 16;
  // Runs waiting; one more is refused rather than kept for later than anyone
  // waits.
  int queueLimit = 1000;
};
