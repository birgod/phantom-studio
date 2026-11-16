#include "core/PhSubsystem.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSubsystem>("Subsystem")
      .module("Core")
      .base_class<PhObject>()
      .method("initialize", &PhSubsystem::initialize)
      .meta(PhMeta::Internal, true)
      .method("finalize", &PhSubsystem::finalize)
      .meta(PhMeta::Internal, true);
}
