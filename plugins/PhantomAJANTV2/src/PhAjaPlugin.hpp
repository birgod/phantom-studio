#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

class PhAjaPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
