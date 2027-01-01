#pragma once

#include <plugin/PhPlugin.hpp>

class PhCyclesPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhCyclesPlugin)
