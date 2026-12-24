#pragma once

#include "plugin/PhPlugin.hpp"

// PhantomUSD: Universal Scene Description, through OpenUSD.
class PhUsdPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
