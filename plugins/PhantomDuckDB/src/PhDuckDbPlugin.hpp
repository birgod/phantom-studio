#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// DuckDB as a SQL driver (PhDuckDbProvider.hpp).
class PhDuckDbPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override {}
};

PH_REGISTER_PLUGIN(PhDuckDbPlugin)
