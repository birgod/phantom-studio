#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhBox2dPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBox2dPlugin();
  ~PhBox2dPlugin() override;

  PhBox2dPlugin(const PhBox2dPlugin &) = delete;
  PhBox2dPlugin &operator=(const PhBox2dPlugin &) = delete;
  PhBox2dPlugin(PhBox2dPlugin &&) = delete;
  PhBox2dPlugin &operator=(PhBox2dPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhBox2dPlugin)
