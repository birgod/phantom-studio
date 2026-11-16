#pragma once

#include "core/PhObject.hpp"

// A server the engine owns and brings up in order (PhEngine). An object like
// any other, so scripts and remote callers reach every one the same way.
class PH_API PhSubsystem : public PhObject {
public:
  ~PhSubsystem() override = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};
