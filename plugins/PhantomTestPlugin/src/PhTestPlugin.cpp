#include "PhTestPlugin.hpp"
#include "PhReflection.hpp"
#include <chrono>
#include <iostream>
#include <string>

struct PhTestPlugin::Impl {
  bool initialized = false;
  std::chrono::steady_clock::time_point startTime;
  std::string pluginVersion = "1.0.0";

  // Plugin-specific data
  int processedCount = 0;

  // Helper methods
  void logMessage(const std::string &message) {
    auto now = std::chrono::steady_clock::now();
    auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime)
            .count();
    std::cout << "[PhTestPlugin " << pluginVersion << "] [+" << elapsed
              << "ms] " << message << std::endl;
  }
};

// --- Constructor & Destructor ---
PhTestPlugin::PhTestPlugin() : _impl(std::make_unique<Impl>()) {
  _impl->startTime = std::chrono::steady_clock::now();
}

PhTestPlugin::~PhTestPlugin() = default;

// --- Interface Implementation ---
bool PhTestPlugin::initialize() {
  if (_impl->initialized) {
    _impl->logMessage("Already initialized.");
    return false;
  }

  _impl->logMessage("Initializing...");

  // Perform any plugin-specific initialization
  // For example: load resources, register types, etc.

  _impl->initialized = true;
  _impl->logMessage("Initialization complete.");
  return true;
}

void PhTestPlugin::finalize() {
  if (!_impl->initialized) {
    return;
  }

  _impl->logMessage("Finalizing...");
  _impl->logMessage("Processed " + std::to_string(_impl->processedCount) +
                    " items.");

  // Perform cleanup

  _impl->initialized = false;
  _impl->logMessage("Finalization complete.");
}

// --- Registration ---
PH_REGISTRATION {
  PhType<PhTestPlugin>("PhTestPlugin")
      .constructor<>()
      .base_class<PhPluginInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhTestPlugin::initialize)
      .method("finalize", &PhTestPlugin::finalize);
}
