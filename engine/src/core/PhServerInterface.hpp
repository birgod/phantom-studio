#pragma once

#include "PhApi.hpp"

class PH_API PhServerInterface {
public:
  virtual ~PhServerInterface() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};
