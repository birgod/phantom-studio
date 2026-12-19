#pragma once

#include <plugin/PhPlugin.hpp>

class PhAjaPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
