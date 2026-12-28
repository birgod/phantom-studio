#pragma once

#include "reflection/PhApi.hpp"

#include <stop_token>

// Who calls a method that waits (PhMeta::Waits) by its name cannot hand it a
// stop token: a tool's arguments are data. So the caller leaves its token here
// for as long as the call takes, on the thread that makes it, and the method
// asks for it.
class PH_API PhCallerStop {
public:
  explicit PhCallerStop(std::stop_token stop);
  ~PhCallerStop();
  PhCallerStop(const PhCallerStop &) = delete;
  PhCallerStop &operator=(const PhCallerStop &) = delete;

  // Of the call this thread is in. One that is never asked, when there is none.
  static std::stop_token token();

private:
  std::stop_token _before;
};
