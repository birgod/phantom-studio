#pragma once

#include <plugin/PhPlugin.hpp>

// Canon EOS cameras through Canon's EDSDK (PhEdsdkCameraResource).
class PhEdsdkPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhEdsdkPlugin)
