#pragma once

#include <PhPlugin.hpp>

class PhTestPlugin : public PhPlugin {
  PH_CLASS(PhTestPlugin, PhPlugin)

public:
  PhTestPlugin();
  ~PhTestPlugin() override;

  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);
};
