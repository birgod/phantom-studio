#pragma once

#include <plugin/PhPlugin.hpp>

// DuckDB as a SQL driver (PhDuckDbProvider.hpp).
class PhDuckDbPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override {}
};

PH_REGISTER_PLUGIN(PhDuckDbPlugin)
