#pragma once

#include <PhPluginInterface.hpp>

class PhTestPlugin : public PhPluginInterface {
public:
  PhTestPlugin() = default;
  virtual ~PhTestPlugin() = default;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhTestPlugin)
