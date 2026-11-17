#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomLightGBM: registers the LightGBM backend (name "lightgbm") with
// PhProviderServer for tabular gradient-boosting inference. The LightGBM SDK is
// confined to this plugin (no vendor dep in Core).
class PhLightGbmPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLightGbmPlugin();
  ~PhLightGbmPlugin() override;

  PhLightGbmPlugin(const PhLightGbmPlugin &) = delete;
  PhLightGbmPlugin &operator=(const PhLightGbmPlugin &) = delete;
  PhLightGbmPlugin(PhLightGbmPlugin &&) = delete;
  PhLightGbmPlugin &operator=(PhLightGbmPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhLightGbmPlugin)
