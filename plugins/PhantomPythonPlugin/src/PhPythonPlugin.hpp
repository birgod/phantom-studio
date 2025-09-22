#pragma once

#include <PhPluginInterface.hpp>
#include <memory>

class PhPythonLanguage;

class PhPythonPlugin : public PhPluginInterface {
  PH_CLASS(PhPythonPlugin, PhPluginInterface)

public:
  PhPythonPlugin() = default;
  virtual ~PhPythonPlugin() = default;

  PH_METHOD_OVERRIDE(bool, initialize)
  PH_METHOD_OVERRIDE(void, finalize)

private:
  std::shared_ptr<PhPythonLanguage> _launguage;
};
