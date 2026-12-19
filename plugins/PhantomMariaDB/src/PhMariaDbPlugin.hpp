#pragma once

#include <plugin/PhPlugin.hpp>

// MariaDB and MySQL as a SQL driver (PhMariaDbProvider.hpp).
class PhMariaDbPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhMariaDbPlugin)
