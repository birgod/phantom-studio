#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

class PhAjaPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
