#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomTorch: registers the LibTorch backend (name "torch") with
// PhProviderServer so graph inference nodes and model resources can run
// TorchScript models. The libtorch SDK is confined to this plugin (no vendor
// dep in Core).
class PhTorchPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTorchPlugin();
  ~PhTorchPlugin() override;

  PhTorchPlugin(const PhTorchPlugin &) = delete;
  PhTorchPlugin &operator=(const PhTorchPlugin &) = delete;
  PhTorchPlugin(PhTorchPlugin &&) = delete;
  PhTorchPlugin &operator=(PhTorchPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhTorchPlugin)
