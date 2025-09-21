#pragma once

#include <PhPlugin.hpp>
#include <memory>

class PhPythonLanguage;

class PhPythonPlugin : public PhPlugin {
  PH_CLASS(PhPythonPlugin, PhPlugin)

public:
  PhPythonPlugin();
  ~PhPythonPlugin() override;

  PH_METHOD_OVERRIDE(bool, initialize)
  PH_METHOD_OVERRIDE(void, finalize)

private:
  std::shared_ptr<PhPythonLanguage> _launguage;
};
