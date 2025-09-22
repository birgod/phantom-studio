#pragma once

#include "PhClass.hpp"

class PH_API PhServerInterface : public PhClass {
  PH_CLASS(PhServerInterface, PhClass)
public:
  virtual ~PhServerInterface() = default;

  PH_PURE_VIRTUAL_METHOD(bool, initialize)
  PH_PURE_VIRTUAL_METHOD(void, finalize)
};

PH_REGISTER_ABSTRACT_CLASS(PhServerInterface)
