#pragma once

#include "PhClass.hpp"

class PH_API PhServer : public PhClass {
  PH_CLASS(PhServer, PhClass)
public:
  PH_API virtual ~PhServer() = default;

  PH_PURE_VIRTUAL_METHOD(bool, initialize)
  PH_PURE_VIRTUAL_METHOD(void, finalize)
};

PH_REGISTER_ABSTRACT_CLASS(PhServer)
