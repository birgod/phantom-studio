#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// ROS 2 inside Phantom Studio: composable nodes run in this process and their
// topics arrive as sensors (PhRosDeviceResource). ROS itself starts on first
// use (PhRosRuntime), so loading the plugin costs nothing on a machine that
// never uses it -- or has no ROS at all.
class PhRosPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRosPlugin)
