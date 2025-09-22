#pragma once

#include "PhServerInterface.hpp"
#include <memory> // For std::unique_ptr

// Forward declare the new wrapper classes
class PhPlatformWindow;
class PhPlatformContext;

class PH_API PhGraphicsServer : public PhServerInterface {
  PH_CLASS(PhGraphicsServer, PhServerInterface)
public:
  PH_API PhGraphicsServer();
  PH_API ~PhGraphicsServer();

  PH_METHOD_OVERRIDE(bool, initialize)
  PH_METHOD_OVERRIDE(void, finalize)

  PH_METHOD(void, render)

private:
  // Use smart pointers to manage the lifetime of the platform objects.
  std::unique_ptr<PhPlatformWindow> _window;
  std::unique_ptr<PhPlatformContext> _glContext;
};
