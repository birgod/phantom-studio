#pragma once

#include <plugin/PhPlugin.hpp>

// Projectors that speak PJLink, as devices (PhPjLinkResource.hpp).
class PhPjLinkPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPjLinkPlugin)
