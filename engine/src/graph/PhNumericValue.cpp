#include "graph/PhNumericValue.hpp"

#include "core/PhColor.hpp"
#include "math/PhExpression.hpp"
#include "math/PhQuaternion.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>

std::optional<PhNumericValue> PhNumericValue::from(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return std::nullopt;
  PhNumericValue result;
  if (const auto q = value.getAs<PhQuaternionf>()) {
    result.kind = Kind::Rotation;
    result.count = 4;
    result.numbers = {q->x(), q->y(), q->z(), q->w()};
    return result;
  }
  const auto read = PhExpressionValue::from(value);
  if (!read)
    return std::nullopt;
  result.count = static_cast<size_t>(read->width);
  result.numbers = read->v;
  if (value.getAs<PhColor>())
    result.kind = Kind::Color;
  else if (result.count > 1)
    result.kind = Kind::Vector;
  return result;
}

PhVariant PhNumericValue::toVariant() const {
  const auto f = [this](size_t i) { return static_cast<float>(numbers[i]); };
  switch (kind) {
  case Kind::Color:
    return PhVariant(std::make_shared<PhColor>(f(0), f(1), f(2), f(3)));
  case Kind::Rotation: {
    const double length = std::sqrt(std::inner_product(
        numbers.begin(), numbers.end(), numbers.begin(), 0.0));
    if (!(length > 0.0))
      return PhVariant(std::make_shared<PhQuaternionf>());
    const auto unit = [&](size_t i) {
      return static_cast<float>(numbers[i] / length);
    };
    return PhVariant(
        std::make_shared<PhQuaternionf>(unit(3), unit(0), unit(1), unit(2)));
  }
  case Kind::Number:
  case Kind::Vector:
    break;
  }
  PhExpressionValue value;
  value.width = static_cast<int>(count);
  value.v = numbers;
  return value.toVariant();
}

bool PhNumericValue::isFinite() const {
  return std::ranges::all_of(all(), [](double x) { return std::isfinite(x); });
}

bool PhNumericValue::turnTowards(const PhNumericValue &other) {
  if (kind != Kind::Rotation ||
      std::inner_product(numbers.begin(), numbers.end(), other.numbers.begin(),
                         0.0) >= 0.0)
    return false;
  for (double &number : numbers)
    number = -number;
  return true;
}
