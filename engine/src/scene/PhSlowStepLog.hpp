#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <memory>

// Writes the steps of the open scenes that took longer than a frame into the
// log, for as long as there is one of these: what they were spent on and what
// was heaviest in them, to be read after the show. Watches from a thread of its
// own, and what it watches pays for being measured (PhStepProfile).
//
// The first is written within a second; what follows it in the same scene is
// gathered, a line for all of `every`, told by the longest of them. A scene
// that never keeps up so fills no disk.
class PH_API PhSlowStepLog {
public:
  explicit PhSlowStepLog(
      std::chrono::milliseconds every = std::chrono::seconds(10));
  // Writes what is gathered.
  ~PhSlowStepLog();
  PhSlowStepLog(const PhSlowStepLog &) = delete;
  PhSlowStepLog &operator=(const PhSlowStepLog &) = delete;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
