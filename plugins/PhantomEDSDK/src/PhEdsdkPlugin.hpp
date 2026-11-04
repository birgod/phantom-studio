#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Canon EOS cameras through Canon's EDSDK (PhEdsdkCameraResource).
class PhEdsdkPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhEdsdkPlugin)
