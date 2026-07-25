#pragma once

#include <cstdint>

// What a registered PhTypeInfo actually describes. Every reflected entity --
// including enums -- lives in the single type registry, so the kind is what
// tells bindings and serialization how to treat it.
enum class PhTypeKind : uint8_t {
  Primitive,
  Class,
  Enum,
  Container,
};
