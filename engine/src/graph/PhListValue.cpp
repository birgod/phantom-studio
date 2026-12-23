#include "graph/PhListValue.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace {

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull();
}

// JSON text of a list or an object as that; anything else as it is.
PhVariant read(const PhVariant &value) {
  if (!value.isString())
    return value;
  const std::string text = value.toString();
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos || (text[first] != '[' && text[first] != '{'))
    return value;
  const auto parsed = phValueFromJson(text);
  return parsed && phIsStructured(*parsed) ? *parsed : value;
}

bool sameNumber(double a, double b, double threshold) {
  if (std::isnan(a) || std::isnan(b))
    return std::isnan(a) && std::isnan(b);
  return a == b || std::abs(a - b) <= threshold;
}

int rankOf(const PhVariant &value) {
  return isNothing(value)    ? 3
         : value.isNumeric() ? 0
         : value.isString()  ? 1
                             : 2;
}

} // namespace

PhValueList phItemsOf(const PhVariant &value) {
  const PhVariant whole = read(value);
  if (isNothing(whole))
    return {};
  if (const auto list = whole.getAs<PhValueList>())
    return *list;
  if (const auto channels = whole.getAs<PhChannels>())
    return {channels->values().begin(), channels->values().end()};
  if (whole.isObjectRef() && !phIsStructured(whole))
    if (const auto numbers = PhNumericValue::from(whole);
        numbers && numbers->count() > 1)
      return {numbers->all().begin(), numbers->all().end()};
  return {whole};
}

PhValueObject phMembersOf(const PhVariant &value) {
  const PhVariant whole = read(value);
  if (const auto channels = whole.getAs<PhChannels>()) {
    PhValueObject members;
    for (size_t i = 0; i < channels->size(); ++i)
      members.emplace((*channels->names())[i], channels->values()[i]);
    return members;
  }
  const auto object = whole.getAs<PhValueObject>();
  return object ? *object : PhValueObject();
}

PhVariant phListValue(PhValueList items) {
  return PhVariant(std::make_shared<PhValueList>(std::move(items)));
}

PhVariant phObjectValue(PhValueObject members) {
  return PhVariant(std::make_shared<PhValueObject>(std::move(members)));
}

bool phSameValue(const PhVariant &a, const PhVariant &b, double threshold) {
  if (isNothing(a) || isNothing(b))
    return isNothing(a) && isNothing(b);
  if (a.isString() || b.isString())
    return a.isString() && b.isString() && a.toString() == b.toString();
  const auto x = PhNumericValue::from(a);
  const auto y = PhNumericValue::from(b);
  // A list of one number is not that number, nor an object a list of what is in
  // it.
  using enum PhNumericValue::Kind;
  if (x && y && (x->count() > 1 || phIsStructured(a) == phIsStructured(b))) {
    if (x->count() != y->count() ||
        (x->names && y->names ? *x->names != *y->names
                              : (x->kind == Object) != (y->kind == Object)))
      return false;
    for (size_t i = 0; i < x->count(); ++i)
      if (!sameNumber(x->numbers[i], y->numbers[i], threshold))
        return false;
    return true;
  }
  if (phIsStructured(a) && phIsStructured(b)) {
    if (a.objectRef() == b.objectRef())
      return true;
    const auto same = [&](const PhVariant &one, const PhVariant &other) {
      return phSameValue(one, other, threshold);
    };
    if (const auto one = a.getAs<PhValueList>()) {
      const auto other = b.getAs<PhValueList>();
      return other && std::ranges::equal(*one, *other, same);
    }
    const auto one = a.getAs<PhValueObject>();
    const auto other = b.getAs<PhValueObject>();
    return one && other &&
           std::ranges::equal(*one, *other, [&](const auto &x, const auto &y) {
             return x.first == y.first && same(x.second, y.second);
           });
  }
  if (a.isObjectRef() && b.isObjectRef())
    return a.objectRef() == b.objectRef();
  return a.isRawRef() && b.isRawRef() && a.rawPtr() == b.rawPtr();
}

std::weak_ordering phCompareValues(const PhVariant &a, const PhVariant &b) {
  const int rank = rankOf(a);
  if (rank != rankOf(b))
    return rank <=> rankOf(b);
  if (rank == 0) {
    const double x = a.toReal();
    const double y = b.toReal();
    // What is no number is after all that are: an order needs a place for it.
    if (std::isnan(x) || std::isnan(y))
      return std::isnan(x) <=> std::isnan(y);
    return x < y   ? std::weak_ordering::less
           : x > y ? std::weak_ordering::greater
                   : std::weak_ordering::equivalent;
  }
  if (rank == 1)
    return a.toString() <=> b.toString();
  const auto one = a.getAs<PhValueList>();
  const auto other = b.getAs<PhValueList>();
  if (rank == 2 && one && other)
    return std::lexicographical_compare_three_way(one->begin(), one->end(),
                                                  other->begin(), other->end(),
                                                  phCompareValues);
  if (rank == 2)
    return phValueJson(a) <=> phValueJson(b);
  return std::weak_ordering::equivalent;
}

std::optional<size_t> phPlaceIn(size_t count, const PhVariant &index) {
  if (!index.isNumeric())
    return std::nullopt;
  const double wanted = std::floor(index.toReal());
  const double at = wanted < 0 ? wanted + static_cast<double>(count) : wanted;
  if (!(at >= 0 && at < static_cast<double>(count)))
    return std::nullopt;
  return static_cast<size_t>(at);
}
