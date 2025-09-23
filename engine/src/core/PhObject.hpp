#pragma once

#include <PhApi.hpp>
#include <string>

class PH_API PhObject {
public:
  explicit PhObject(int64_t id = -1);
  virtual ~PhObject() = default;

private:
  int64_t _id = -1;
  std::string _name;
};
