#pragma once

#include "PhVariant.hpp"
#include <functional>
#include <typeindex>
#include <vector>

class PhTypeInfo;

struct PhConstructorInfo {
  size_t parameterCount = 0;
  std::vector<std::type_index> parameterTypes;
  std::function<PhVariant(PhVariant *, size_t)> construct;
  std::vector<PhVariant> defaultArguments;

  bool isValid() const noexcept { return construct != nullptr; }
};
