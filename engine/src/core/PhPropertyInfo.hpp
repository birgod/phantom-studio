#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <functional>
#include <string>

class PhTypeInfo;

struct PH_API PhPropertyInfo {
  std::string name;
  PhTypeInfo *type = nullptr;
  std::function<PhVariant(void *)> getter;
  std::function<void(void *, const PhVariant &)> setter;
  bool isReadOnly = false;
  PhVariant metadata;

  PhVariant getValue(void *object) const {
    if (!object || !getter) {
      return PhVariant();
    }
    return getter(object);
  }

  bool setValue(void *object, const PhVariant &value) {
    if (!object || !setter || isReadOnly) {
      return false;
    }
    setter(object, value);
    return true;
  }

  bool isValid() const noexcept {
    return !name.empty() && type != nullptr && getter != nullptr;
  }
};
