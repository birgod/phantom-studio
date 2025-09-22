#include "PhTestPlugin.hpp"
#include <iostream>

bool PhTestPlugin::initialize() {
  std::cout << "PhantomTestPlugin: Initialized." << std::endl;
  return true;
}

void PhTestPlugin::finalize() {
  std::cout << "PhantomTestPlugin: Finalized." << std::endl;
}

PH_REGISTER_PLUGIN_CLASS(PhTestPlugin)
