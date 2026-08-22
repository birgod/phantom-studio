#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Registers the reader chips this plugin drives with PhRfidServer.
class PhRfidChipPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRfidChipPlugin)
