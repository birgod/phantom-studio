#pragma once

#include "PhVariant.hpp"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhObject;

struct PhPropertyInfo {
  std::string name;
  std::function<PhVariant(const PhVariant *)> getter;
  std::function<void(PhObject *, const PhVariant &)> setter;
};

struct PhMethodInfo {
  std::string name;
  std::function<PhVariant(PhObject *, const std::vector<PhVariant> &)> invoker;
};

struct PhClassInfo {
  std::string name;
  std::function<std::unique_ptr<PhObject>()> factory;
  std::unordered_map<std::string, PhPropertyInfo> properties;
  std::unordered_map<std::string, PhMethodInfo> methods;
};
