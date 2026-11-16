#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Azure Kinect DK cameras as sensor devices (PhAzureKinectDeviceResource).
class PhAzureKinectPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhAzureKinectPlugin)
