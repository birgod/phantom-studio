#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <functional>
#include <span>
#include <string>
#include <vector>

class PhTypeInfo;

struct PH_API PhMethodInfo {
  std::string name;
  PhTypeInfo *returnType = nullptr;
  std::vector<PhTypeInfo *> parameterTypes;
  std::function<PhVariant(void *, PhVariant *, size_t)> invoke;
  bool isConst = false;
  bool isStatic = false;
  PhVariant metadata;

  PhVariant call(void *object, std::span<PhVariant> args) {
    if (!invoke) {
      return PhVariant();
    }

    if (!isStatic && !object) {
      return PhVariant();
    }

    if (args.size() != parameterTypes.size()) {
      return PhVariant();
    }

    return invoke(object, args.data(), args.size());
  }

  bool matches(std::span<PhTypeInfo *> argTypes) const {
    if (argTypes.size() != parameterTypes.size()) {
      return false;
    }

    for (size_t i = 0; i < argTypes.size(); ++i) {
      if (parameterTypes[i] != argTypes[i]) {
        return false;
      }
    }

    return true;
  }

  bool isValid() const noexcept { return !name.empty() && invoke != nullptr; }
};
