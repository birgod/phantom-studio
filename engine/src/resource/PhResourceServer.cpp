#include "PhResourceServer.hpp"
#include <iostream>

bool PhResourceServer::initialize() {
  std::cout << "PhResourceServer initialized." << std::endl;
  return true;
}

void PhResourceServer::finalize() {
  std::cout << "PhResourceServer finalized." << std::endl;
}

PH_REGISTER_CLASS(PhResourceServer)
