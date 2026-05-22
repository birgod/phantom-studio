#include "PhSubsystem.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSubsystem>("PhSubsystem")
      .method("initialize", &PhSubsystem::initialize)
      .method("finalize", &PhSubsystem::finalize);
}
