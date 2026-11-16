#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhMujocoPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMujocoPlugin();
  ~PhMujocoPlugin() override;

  PhMujocoPlugin(const PhMujocoPlugin &) = delete;
  PhMujocoPlugin &operator=(const PhMujocoPlugin &) = delete;
  PhMujocoPlugin(PhMujocoPlugin &&) = delete;
  PhMujocoPlugin &operator=(PhMujocoPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhMujocoPlugin)
