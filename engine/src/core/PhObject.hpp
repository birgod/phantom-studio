#pragma once

#include "PhClass.hpp"
#include <string>

class PH_API PhObject : public PhClass {
  PH_CLASS(PhObject, PhClass)

public:
  PH_EXPLICIT_CONSTRUCTOR(PhObject, int64_t id = -1)
  virtual ~PhObject() = default;

  PH_PROPERTY(int64_t, Id, -1)
  PH_PROPERTY(std::string, Name, "")

  PH_METHOD(double, add, double x, double y)
  PH_METHOD(double, multiply, double x, double y = 0.0)
  PH_METHOD(void, reset)
};
