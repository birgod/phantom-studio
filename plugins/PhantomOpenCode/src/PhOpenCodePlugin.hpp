#pragma once

#include <plugin/PhPlugin.hpp>

#include <memory>

// Registers the OpenCode provider with the AI server.
class PhOpenCodePlugin : public PhPlugin {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpenCodePlugin();
  ~PhOpenCodePlugin() override;

  PhOpenCodePlugin(const PhOpenCodePlugin &) = delete;
  PhOpenCodePlugin &operator=(const PhOpenCodePlugin &) = delete;
  PhOpenCodePlugin(PhOpenCodePlugin &&) = delete;
  PhOpenCodePlugin &operator=(PhOpenCodePlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOpenCodePlugin)
