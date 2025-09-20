#include "PhGraphicsServer.hpp"
#include <iostream>

bool PhGraphicsServer::initialize() {
  std::cout << "PhGraphicsServer Initialized." << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

void PhGraphicsServer::render() {
  std::cout << "PhGraphicsServer rendering frame..." << std::endl;
}

PH_REGISTER_CLASS(PhGraphicsServer)
