#pragma once

#include <PhPluginInterface.hpp>

class PhTestPlugin : public PhPluginInterface {
  PH_CLASS(PhTestPlugin, PhPluginInterface)

public:
  PhTestPlugin() = default;
  virtual ~PhTestPlugin() = default;

  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);
};
