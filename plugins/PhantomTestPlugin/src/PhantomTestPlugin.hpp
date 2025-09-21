#pragma once

#include <PhPlugin.hpp>

class PhantomTestPlugin : public PhPlugin {
  PH_CLASS(PhantomTestPlugin, PhPlugin)

public:
  PhantomTestPlugin();
  ~PhantomTestPlugin() override;

  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);
};
