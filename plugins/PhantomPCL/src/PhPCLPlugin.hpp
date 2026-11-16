#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhPCLPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPCLPlugin();
  ~PhPCLPlugin() override;

  PhPCLPlugin(const PhPCLPlugin &) = delete;
  PhPCLPlugin &operator=(const PhPCLPlugin &) = delete;
  PhPCLPlugin(PhPCLPlugin &&) = delete;
  PhPCLPlugin &operator=(PhPCLPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhPCLPlugin)
