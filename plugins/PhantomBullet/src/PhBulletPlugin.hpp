#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhBulletPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBulletPlugin();
  ~PhBulletPlugin() override;

  PhBulletPlugin(const PhBulletPlugin &) = delete;
  PhBulletPlugin &operator=(const PhBulletPlugin &) = delete;
  PhBulletPlugin(PhBulletPlugin &&) = delete;
  PhBulletPlugin &operator=(PhBulletPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhBulletPlugin)
