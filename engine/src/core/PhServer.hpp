#pragma once

#include "PhClass.hpp"

class PhServer : public PhClass {
  PH_CLASS(PhServer, PhClass)
public:
  virtual ~PhServer() = default;

  PH_PURE_VIRTUAL_METHOD(bool, initialize)
  PH_PURE_VIRTUAL_METHOD(void, finalize)
};
