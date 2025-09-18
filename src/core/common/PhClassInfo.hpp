#pragma once

#include "PhVariant.hpp"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhClass;

struct PhPropertyInfo {
  std::string_view name;
  std::function<PhVariant(const PhVariant *)> getter;
  std::function<void(PhClass *, const PhVariant &)> setter;
};

struct PhMethodInfo {
  std::string_view name;
  std::function<PhVariant(PhClass *, const std::vector<PhVariant> &)> invoker;
};

struct PhClassInfo {
  std::string_view name;
  std::function<std::unique_ptr<PhClass>()> factory;
  std::unordered_map<std::string, PhPropertyInfo> properties;
  std::unordered_map<std::string, PhMethodInfo> methods;
};
