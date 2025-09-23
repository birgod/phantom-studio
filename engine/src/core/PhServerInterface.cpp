#include "PhServerInterface.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhServerInterface>("PhServerInterface")
      .method("initialize", &PhServerInterface::initialize)
      .method("finalize", &PhServerInterface::finalize);
}
