#pragma once

#include <plugin/PhPlugin.hpp>

// DMX lighting over the network as devices (PhDmxOutputResource.hpp,
// PhDmxInputResource.hpp) and graph nodes.
class PhDMXPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhDMXPlugin)
