#include "PhSubsystem.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSubsystem>("PhSubsystem")
      .module("Core")
      .method("initialize", &PhSubsystem::initialize)
      .method("finalize", &PhSubsystem::finalize);
}
