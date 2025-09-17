#pragma once

#include "PhClass.hpp"
#include <string>

class PhObject : public PhClass {
  PH_CLASS(PhObject, PhClass)
  PH_PROPERTY(int64_t, Id, -1)
  PH_PROPERTY(std::string, Name, "")
public:
  explicit PhObject(int id = -1);
  virtual ~PhObject() = default;
};
