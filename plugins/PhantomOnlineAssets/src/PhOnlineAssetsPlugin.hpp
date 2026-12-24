#pragma once

#include <plugin/PhPlugin.hpp>

// The asset sites that need no account, for the Online Assets panel
// (PhAssetSourceServer).
class PhOnlineAssetsPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhOnlineAssetsPlugin)
