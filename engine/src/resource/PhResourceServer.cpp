#include "PhResourceServer.hpp"
#include "PhReflection.hpp"
#include <iostream>

PH_REGISTRATION {
  PhType<PhResourceServer>("PhResourceServer")
      .constructor<>()
      .base_class<PhServerInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize);
}

bool PhResourceServer::initialize() {
  std::cout << "PhResourceServer initialized." << std::endl;
  return true;
}

void PhResourceServer::finalize() {
  std::cout << "PhResourceServer finalized." << std::endl;
}
