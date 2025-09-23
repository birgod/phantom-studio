#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <functional>

class PhTypeInfo;

struct PH_API PhBaseClassInfo {
  PhTypeInfo *type = nullptr;
  std::function<void *(void *)> castFunc;
  size_t offset = 0;

  bool isValid() const noexcept {
    return type != nullptr && castFunc != nullptr;
  }
};
