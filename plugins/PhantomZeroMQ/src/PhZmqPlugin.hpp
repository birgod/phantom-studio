#pragma once

#include <plugin/PhPlugin.hpp>

// ZeroMQ sockets as graph nodes (PhZmqNodes.hpp).
class PhZmqPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhZmqPlugin)
