#pragma once

#include <plugin/PhPlugin.hpp>

#include <memory>

class PhRaspberryPiPlugin : public PhPlugin {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRaspberryPiPlugin();
  ~PhRaspberryPiPlugin() override;

  PhRaspberryPiPlugin(const PhRaspberryPiPlugin &) = delete;
  PhRaspberryPiPlugin &operator=(const PhRaspberryPiPlugin &) = delete;
  PhRaspberryPiPlugin(PhRaspberryPiPlugin &&) = delete;
  PhRaspberryPiPlugin &operator=(PhRaspberryPiPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhRaspberryPiPlugin)
