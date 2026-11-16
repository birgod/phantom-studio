#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// FreeD's receiving side as a device (PhFreeDReceiverResource.hpp).
class PhFreeDPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhFreeDPlugin)
