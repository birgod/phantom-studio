#pragma once

#include <PhObject.hpp>
#include <PhPluginInterface.hpp>
#include <memory>

class PhPythonLanguage;

class PhPythonPlugin : public PhPluginInterface, public PhObject {

public:
  PhPythonPlugin() = default;
  virtual ~PhPythonPlugin() = default;

  bool initialize() override;
  void finalize() override;

private:
  std::shared_ptr<PhPythonLanguage> _language;
};

PH_REGISTER_PLUGIN(PhPythonPlugin)
