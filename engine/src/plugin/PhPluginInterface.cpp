#include "PhPluginInterface.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhPluginInterface>("PhPluginInterface")
      .method("initialize", &PhPluginInterface::initialize)
      .method("finalize", &PhPluginInterface::finalize);
}
