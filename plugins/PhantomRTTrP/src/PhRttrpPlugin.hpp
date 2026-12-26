#pragma once

#include <plugin/PhPlugin.hpp>

// RTTrPM, received (PhRttrpmReceiverResource.hpp).
class PhRttrpPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRttrpPlugin)
