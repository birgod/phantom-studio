#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <functional>
#include <span>
#include <vector>

class PhTypeInfo;

struct PH_API PhConstructorInfo {
  size_t parameterCount = 0;
  std::vector<PhTypeInfo *> parameterTypes;
  std::function<PhVariant(PhVariant *, size_t)> construct;
  std::vector<PhVariant> defaultArguments;

  bool matches(std::span<PhTypeInfo *> argTypes) const {
    if (argTypes.size() > parameterCount) {
      return false;
    }

    size_t requiredParams = parameterCount - defaultArguments.size();
    if (argTypes.size() < requiredParams) {
      return false;
    }

    for (size_t i = 0; i < argTypes.size(); ++i) {
      if (parameterTypes[i] != argTypes[i]) {
        return false;
      }
    }

    return true;
  }

  bool isValid() const noexcept { return construct != nullptr; }
};
