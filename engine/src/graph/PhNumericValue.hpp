#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>

// A pin's value as the one to four numbers it is made of, for a node that does
// the same to each of them, and back as what it was: a colour stays a colour.
struct PH_API PhNumericValue {
  enum class Kind {
    Number,
    Vector,
    Color,
    Rotation, // a quaternion's x, y, z and w
  };

  Kind kind = Kind::Number;
  size_t count = 1;
  std::array<double, 4> numbers{};

  std::span<double> all() { return {numbers.data(), count}; }
  std::span<const double> all() const { return {numbers.data(), count}; }

  // What PhExpressionValue takes, and rotations. Nothing for anything else, and
  // for no value at all.
  static std::optional<PhNumericValue> from(const PhVariant &value);
  // A rotation is given back at length 1.
  PhVariant toVariant() const;

  bool isFinite() const;
  // Whether the numbers of one mean what those of the other do.
  bool isLike(const PhNumericValue &other) const {
    return kind == other.kind && count == other.count;
  }
  // The other way of writing the same rotation, when that is the one nearer to
  // `other`: what goes from one to the other then goes the short way. Of a
  // rotation only. True when it turned.
  bool turnTowards(const PhNumericValue &other);
};
