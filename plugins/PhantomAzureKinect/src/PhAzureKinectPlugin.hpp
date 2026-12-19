#pragma once

#include <plugin/PhPlugin.hpp>

// Azure Kinect DK cameras as sensor devices (PhAzureKinectDeviceResource).
class PhAzureKinectPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhAzureKinectPlugin)
