#pragma once

#include <plugin/PhPlugin.hpp>

#include <memory>

class PhJetsonPlugin : public PhPlugin {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJetsonPlugin();
  ~PhJetsonPlugin() override;

  PhJetsonPlugin(const PhJetsonPlugin &) = delete;
  PhJetsonPlugin &operator=(const PhJetsonPlugin &) = delete;
  PhJetsonPlugin(PhJetsonPlugin &&) = delete;
  PhJetsonPlugin &operator=(PhJetsonPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhJetsonPlugin)
