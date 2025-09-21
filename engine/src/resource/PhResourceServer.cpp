#include "PhResourceServer.hpp"
#include <iostream> // For placeholder implementation

PH_REGISTER_CLASS(PhResourceServer)

PhResourceServer::PhResourceServer() {}

PhResourceServer::~PhResourceServer() {}

bool PhResourceServer::initialize() {
  std::cout << "PhResourceServer initialized." << std::endl;
  return true;
}

void PhResourceServer::finalize() {
  std::cout << "PhResourceServer finalized." << std::endl;
}
