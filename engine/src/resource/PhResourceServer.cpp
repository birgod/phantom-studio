#include "PhResourceServer.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhResourceServer::Impl {
  bool initialized = false;

  // Future expansion: resource management data structures
  // std::unordered_map<std::string, std::shared_ptr<PhResource>> resources;
  // std::unordered_map<std::string, std::string> resourcePaths;
};

// --- Constructor & Destructor ---
PhResourceServer::PhResourceServer() : _impl(std::make_unique<Impl>()) {}

PhResourceServer::~PhResourceServer() = default;

// --- Interface Implementation ---
bool PhResourceServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhResourceServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhResourceServer initialized." << std::endl;
  _impl->initialized = true;
  return true;
}

void PhResourceServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  // Future: cleanup resources
  std::cout << "PhResourceServer finalized." << std::endl;
  _impl->initialized = false;
}

// --- Registration ---
PH_REGISTRATION {
  PhType<PhResourceServer>("PhResourceServer")
      .constructor<>()
      .base_class<PhServerInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize);
}
