#pragma once

#include <plugin/PhPlugin.hpp>

class PhShaderGraphPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhShaderGraphPlugin)
