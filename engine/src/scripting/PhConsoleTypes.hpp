#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct PH_API PhConsoleEntry {
  uint64_t sequence = 0;
  std::string language;
  std::string input;
  bool success = false;
  PhVariant value;
  std::string output;
  std::string error;
  std::string diagnostic;
};

struct PH_API PhConsoleSnapshot {
  std::vector<PhConsoleEntry> entries;
  uint64_t nextSequence = 1;
};
