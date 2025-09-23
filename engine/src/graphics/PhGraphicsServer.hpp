#pragma once

#include "PhServerInterface.hpp"
#include <memory> // For std::unique_ptr

// Forward declare the new wrapper classes
class PhPlatformWindow;
class PhPlatformContext;

class PH_API PhGraphicsServer : public PhServerInterface {
public:
  PhGraphicsServer();
  ~PhGraphicsServer();

  bool initialize() override;
  void finalize() override;

  void render();

private:
  // Use smart pointers to manage the lifetime of the platform objects.
  std::unique_ptr<PhPlatformWindow> _window;
  std::unique_ptr<PhPlatformContext> _glContext;
};
