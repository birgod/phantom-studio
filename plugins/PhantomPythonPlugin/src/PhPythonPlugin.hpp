#pragma once

#include <PhObject.hpp>
#include <PhPluginInterface.hpp>
#include <memory>

class PhPythonPlugin : public PhPluginInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPythonPlugin();
  ~PhPythonPlugin() override;

  // Delete copy/move to avoid issues
  PhPythonPlugin(const PhPythonPlugin &) = delete;
  PhPythonPlugin &operator=(const PhPythonPlugin &) = delete;
  PhPythonPlugin(PhPythonPlugin &&) = delete;
  PhPythonPlugin &operator=(PhPythonPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhPythonPlugin)
