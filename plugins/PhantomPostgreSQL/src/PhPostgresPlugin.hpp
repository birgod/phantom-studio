#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PostgreSQL as a SQL driver (PhPostgresProvider.hpp).
class PhPostgresPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhPostgresPlugin)
