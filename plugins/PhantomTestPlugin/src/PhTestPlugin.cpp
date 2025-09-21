#include "PhTestPlugin.hpp"
#include <iostream>

PhTestPlugin::PhTestPlugin() {
  std::cout << "PhantomTestPlugin: Constructor" << std::endl;
}

PhTestPlugin::~PhTestPlugin() {
  std::cout << "PhantomTestPlugin: Destructor" << std::endl;
}

bool PhTestPlugin::initialize() {
  std::cout << "PhantomTestPlugin: Initialized." << std::endl;
  return true;
}

void PhTestPlugin::finalize() {
  std::cout << "PhantomTestPlugin: Finalized." << std::endl;
}

PH_REGISTER_CLASS(PhTestPlugin)
PH_REGISTER_PLUGIN(PhTestPlugin)
