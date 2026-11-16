#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// ZeroMQ sockets as graph nodes (PhZmqNodes.hpp).
class PhZmqPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhZmqPlugin)
