#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

// Heterogeneous hash so name lookups taking std::string_view do not have to
// materialise a std::string first. Property and type lookups by name are on the
// hot path of serialization and the property panel, and used to allocate on
// every single call.
struct PhStringHash {
  using is_transparent = void;

  size_t operator()(std::string_view value) const noexcept {
    return std::hash<std::string_view>{}(value);
  }
};

template <typename Value>
using PhStringMap =
    std::unordered_map<std::string, Value, PhStringHash, std::equal_to<>>;
