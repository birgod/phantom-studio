#include "PhSubsystem.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSubsystem>("Subsystem")
      .module("Core")
      .method("initialize", &PhSubsystem::initialize)
      .method("finalize", &PhSubsystem::finalize);
}
