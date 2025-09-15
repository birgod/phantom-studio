#pragma once

#include "PhProperty.hpp"
#include <string>
#include <unordered_map>

class PhObject {
  PH_PROPERTY(int64_t, Id, -1)
  PH_PROPERTY(std::string, Name, "")
public:
  explicit PhObject(int id = -1);
  virtual ~PhObject() = default;

  void addProperty(const std::string &key, PhProperty *value);
  const PhProperty *getProperty(const std::string &key) const;

protected:
  std::unordered_map<std::string, PhProperty *> _properties;
};
