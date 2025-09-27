#pragma once

#include <PhObject.hpp>
#include <PhPluginInterface.hpp>
#include <memory>

class PhTestPlugin : public PhPluginInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTestPlugin();
  ~PhTestPlugin() override;

  // Delete copy/move to avoid issues
  PhTestPlugin(const PhTestPlugin &) = delete;
  PhTestPlugin &operator=(const PhTestPlugin &) = delete;
  PhTestPlugin(PhTestPlugin &&) = delete;
  PhTestPlugin &operator=(PhTestPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

// Register plugin for dynamic loading
PH_REGISTER_PLUGIN(PhTestPlugin)
