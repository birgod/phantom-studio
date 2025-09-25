#pragma once

#include <cstddef>
#include <functional>

class PhTypeInfo;

struct PhBaseClassInfo {
  PhTypeInfo *type = nullptr;
  std::function<void *(void *)> castFunc;
  size_t offset = 0;

  bool isValid() const noexcept {
    return type != nullptr && castFunc != nullptr;
  }
};
