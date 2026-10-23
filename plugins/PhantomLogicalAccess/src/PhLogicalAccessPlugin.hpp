#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Readers reached through liblogicalaccess, as RFID reader devices
// (PhLogicalAccessReaderResource).
class PhLogicalAccessPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhLogicalAccessPlugin)
