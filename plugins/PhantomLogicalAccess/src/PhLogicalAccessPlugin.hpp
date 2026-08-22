#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Registers the liblogicalaccess reader backend with PhRfidServer.
class PhLogicalAccessPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhLogicalAccessPlugin)
