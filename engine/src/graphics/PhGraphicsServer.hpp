#pragma once

#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PhPlatformWindow;
class PhPlatformContext;

class PH_API PhGraphicsServer : public PhServerInterface, public PhObject {
public:
  PhGraphicsServer();
  ~PhGraphicsServer();

  bool initialize() override;
  void finalize() override;

  void render();

private:
  std::unique_ptr<PhPlatformWindow> _window;
  std::unique_ptr<PhPlatformContext> _glContext;
};
