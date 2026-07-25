#include "PhSubsystem.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSubsystem>("PhSubsystem")
      .module("Phantom.Core")
      .method("initialize", &PhSubsystem::initialize)
      .method("finalize", &PhSubsystem::finalize);
}
