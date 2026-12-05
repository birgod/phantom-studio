#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// SQLite as a SQL driver (PhSqliteProvider.hpp).
class PhSqlitePlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhSqlitePlugin)
