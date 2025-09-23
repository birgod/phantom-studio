#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <concepts>
#include <functional>
#include <ranges>
#include <span>
#include <string>
#include <vector>

class PhTypeInfo;

template <typename T>
concept PhVariantConvertible = std::convertible_to<T, PhVariant>;

struct PH_API PhMethodInfo {
  std::string name;
  PhTypeInfo *returnType = nullptr;
  std::vector<PhTypeInfo *> parameterTypes;
  std::function<PhVariant(void *, PhVariant *, size_t)> invoke;
  bool isConst = false;
  bool isStatic = false;
  PhVariant metadata;

  template <std::ranges::contiguous_range Container>
    requires PhVariantConvertible<std::ranges::range_value_t<Container>>
  PhVariant call(void *object, const Container &args) {
    std::vector<PhVariant> vec(std::ranges::begin(args),
                               std::ranges::end(args));
    return call(object, std::span<const PhVariant>(vec));
  }

  PhVariant call(void *object, std::initializer_list<PhVariant> args) {
    return call(object, std::span<const PhVariant>(args.begin(), args.end()));
  }

  PhVariant call(void *object, std::span<const PhVariant> args) {
    if (!invoke) {
      return PhVariant();
    }

    if (!isStatic && !object) {
      return PhVariant();
    }

    if (args.size() != parameterTypes.size()) {
      return PhVariant();
    }

    // Create mutable copy for invoke
    std::vector<PhVariant> mutableArgs(args.begin(), args.end());
    return invoke(object, mutableArgs.data(), mutableArgs.size());
  }

  PhVariant call(void *object) {
    return call(object, std::span<const PhVariant>{});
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
