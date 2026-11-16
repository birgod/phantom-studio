#include "plugin/PhPlugin.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhPlugin>("Plugin")
      .module("Plugin")
      .method("initialize", &PhPlugin::initialize)
      .method("finalize", &PhPlugin::finalize);
}
