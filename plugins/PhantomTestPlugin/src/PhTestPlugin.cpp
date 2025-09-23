#include "PhTestPlugin.hpp"
#include "PhReflection.hpp"
#include <iostream>

PH_REGISTRATION {
  PhType<PhTestPlugin>("PhTestPlugin")
      .constructor()
      .base_class<PhPluginInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhTestPlugin::initialize)
      .method("finalize", &PhTestPlugin::finalize);
}

bool PhTestPlugin::initialize() {
  std::cout << "PhantomTestPlugin: Initialized." << std::endl;
  return true;
}

void PhTestPlugin::finalize() {
  std::cout << "PhantomTestPlugin: Finalized." << std::endl;
}
