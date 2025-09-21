#include "PhantomTestPlugin.hpp"
#include <iostream>

PhantomTestPlugin::PhantomTestPlugin() {
  std::cout << "PhantomTestPlugin: Constructor" << std::endl;
}

PhantomTestPlugin::~PhantomTestPlugin() {
  std::cout << "PhantomTestPlugin: Destructor" << std::endl;
}

bool PhantomTestPlugin::initialize() {
  std::cout << "PhantomTestPlugin: Initialized." << std::endl;
  return true;
}

void PhantomTestPlugin::finalize() {
  std::cout << "PhantomTestPlugin: Finalized." << std::endl;
}

PH_REGISTER_CLASS(PhantomTestPlugin)
PH_REGISTER_PLUGIN(PhantomTestPlugin)
