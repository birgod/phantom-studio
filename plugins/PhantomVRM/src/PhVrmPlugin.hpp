#pragma once

#include <plugin/PhPlugin.hpp>

// VRM avatars as assets (PhVrmContainer3dResource.hpp).
class PhVrmPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhVrmPlugin)
