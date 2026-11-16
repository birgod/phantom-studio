#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhFtdiPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFtdiPlugin();
  ~PhFtdiPlugin() override;

  PhFtdiPlugin(const PhFtdiPlugin &) = delete;
  PhFtdiPlugin &operator=(const PhFtdiPlugin &) = delete;
  PhFtdiPlugin(PhFtdiPlugin &&) = delete;
  PhFtdiPlugin &operator=(PhFtdiPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhFtdiPlugin)
