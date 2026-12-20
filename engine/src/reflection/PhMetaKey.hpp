#pragma once

#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <string>
#include <string_view>

// The names metadata is stated and read under. A key carries the type of what
// it says, so a value of another type does not compile, and what a reader gets
// where nothing is said.
//
// A key lives with the code that reads it: the ones reflection itself, or any
// consumer of it, understands are in PhMeta.hpp, and each module's in a header
// of its own (asset/PhAssetMeta.hpp, scene/PhSceneMeta.hpp ...), all in the one
// PhMeta namespace.

// Stated or not: `.meta(PhMeta::NoLease)`.
struct PhMetaFlag {
  std::string_view name;
};

// A value: `.meta(PhMeta::Min, 0)`. The types there are are the ones below and
// the ones PhMetadataHolder takes: bool, int64_t, double.
template <typename T> struct PhMetaKey {
  using Argument = T;
  std::string_view name;
  T fallback{};
};

// Taken as a view, so a literal costs the registration no std::string.
template <> struct PhMetaKey<std::string> {
  using Argument = std::string_view;
  std::string_view name;
  std::string_view fallback{};
};

// A value of whatever type the thing it is about has. Invalid when not stated.
template <> struct PhMetaKey<PhVariant> {
  using Argument = const PhVariant &;
  std::string_view name;
};
