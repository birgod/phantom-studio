#pragma once

#include <plugin/PhPlugin.hpp>

// DMX lighting over the network as a device (PhDmxOutputResource.hpp) and a
// graph node (PhDmxSendNode.hpp).
class PhDMXPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhDMXPlugin)
