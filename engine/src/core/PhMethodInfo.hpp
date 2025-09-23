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
  std::vector<PhVariant> defaultArguments;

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

    size_t requiredParams = parameterTypes.size() - defaultArguments.size();
    if (args.size() < requiredParams || args.size() > parameterTypes.size()) {
      return PhVariant();
    }

    std::vector<PhVariant> finalArgs;
    if (args.size() < parameterTypes.size()) {
      finalArgs.assign(args.begin(), args.end());
      size_t missingArgs = parameterTypes.size() - args.size();
      finalArgs.insert(finalArgs.end(), defaultArguments.end() - missingArgs,
                       defaultArguments.end());
    } else {
      finalArgs.assign(args.begin(), args.end());
    }

    return invoke(object, finalArgs.data(), finalArgs.size());
  }

  PhVariant call(void *object) {
    return call(object, std::span<const PhVariant>{});
  }

  bool matches(std::span<PhTypeInfo *> argTypes) const {
    size_t requiredParams = parameterTypes.size() - defaultArguments.size();
    if (argTypes.size() < requiredParams ||
        argTypes.size() > parameterTypes.size()) {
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
