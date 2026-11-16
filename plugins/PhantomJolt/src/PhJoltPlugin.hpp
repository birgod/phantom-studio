#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhJoltPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJoltPlugin();
  ~PhJoltPlugin() override;

  PhJoltPlugin(const PhJoltPlugin &) = delete;
  PhJoltPlugin &operator=(const PhJoltPlugin &) = delete;
  PhJoltPlugin(PhJoltPlugin &&) = delete;
  PhJoltPlugin &operator=(PhJoltPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhJoltPlugin)
