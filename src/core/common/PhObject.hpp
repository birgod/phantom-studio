#pragma once

#include "PhClass.hpp"
#include "PhClassDB.hpp"
#include "PhVariant.hpp"
#include <string>
#include <unordered_map>

class PhObject : public PhClass {
  PH_CLASS(PhObject, PhClass)
  PH_PROPERTY(int64_t, Id, -1)
  PH_PROPERTY(std::string, Name, "")
public:
  explicit PhObject(int id = -1);
  virtual ~PhObject() = default;

  void addProperty(const std::string &key, PhVariant *value);
  const PhVariant *getProperty(const std::string &key) const;

protected:
  std::unordered_map<std::string, PhVariant *> _properties;
};
