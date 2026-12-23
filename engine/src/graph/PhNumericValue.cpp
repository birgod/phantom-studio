#include "graph/PhNumericValue.hpp"

#include "core/PhColor.hpp"
#include "math/PhExpression.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

using List = std::vector<PhVariant>;
using Object = std::map<std::string, PhVariant>;

// Yes and no are no amounts, though they count as numbers.
bool isAmount(const PhVariant &value) {
  return value.isNumeric() && !value.isBool();
}

std::shared_ptr<const PhChannels::Names> namesOf(PhNumericValue::Kind kind,
                                                 size_t count) {
  using Names = PhChannels::Names;
  static const std::array<std::shared_ptr<const Names>, 5> vectors = {
      std::make_shared<const Names>(),
      std::make_shared<const Names>(Names{"x"}),
      std::make_shared<const Names>(Names{"x", "y"}),
      std::make_shared<const Names>(Names{"x", "y", "z"}),
      std::make_shared<const Names>(Names{"x", "y", "z", "w"})};
  static const auto color =
      std::make_shared<const Names>(Names{"r", "g", "b", "a"});
  if (kind == PhNumericValue::Kind::Color)
    return color;
  if ((kind == PhNumericValue::Kind::Vector ||
       kind == PhNumericValue::Kind::Rotation) &&
      count < vectors.size())
    return vectors[count];
  return PhChannels::numbered(count);
}

} // namespace

std::optional<PhNumericValue> PhNumericValue::from(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return std::nullopt;
  PhNumericValue result;
  if (isAmount(value)) {
    result.numbers.front() = value.toReal();
    return result;
  }
  if (const auto channels = value.getAs<PhChannels>()) {
    result.kind = Kind::Channels;
    result.numbers = channels->values();
    result.names = channels->names();
    return result;
  }
  if (const auto tensor = value.getAs<PhTensor>()) {
    auto numbers = PhChannels::numbersOf(*tensor);
    if (!numbers)
      return std::nullopt;
    result.kind = Kind::Tensor;
    result.numbers = std::move(*numbers);
    result.shape = tensor->shape();
    result.layout = tensor->layout();
    return result;
  }
  if (const auto q = value.getAs<PhQuaternionf>()) {
    result.kind = Kind::Rotation;
    result.numbers = {q->x(), q->y(), q->z(), q->w()};
    return result;
  }
  if (const auto object = value.getAs<Object>()) {
    if (object->empty() || !std::ranges::all_of(*object, [](const auto &each) {
          return isAmount(each.second);
        }))
      return std::nullopt;
    auto names = std::make_shared<PhChannels::Names>();
    result.kind = Kind::Object;
    result.numbers.clear();
    for (const auto &[name, member] : *object) {
      names->push_back(name);
      result.numbers.push_back(member.toReal());
    }
    result.names = std::move(names);
    return result;
  }
  if (const auto list = value.getAs<List>(); list && list->size() > 4) {
    if (!std::ranges::all_of(*list, isAmount))
      return std::nullopt;
    result.kind = Kind::List;
    result.numbers.clear();
    for (const PhVariant &each : *list)
      result.numbers.push_back(each.toReal());
    return result;
  }
  const auto read = PhExpressionValue::from(value);
  if (!read)
    return std::nullopt;
  result.numbers.assign(read->v.begin(), read->v.begin() + read->width);
  if (value.getAs<PhColor>())
    result.kind = Kind::Color;
  else if (result.count() > 1)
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
  case Kind::Channels:
    return PhVariant(std::make_shared<PhChannels>(names, numbers));
  case Kind::List:
    return PhVariant(std::make_shared<List>(numbers.begin(), numbers.end()));
  case Kind::Object: {
    auto object = std::make_shared<Object>();
    for (size_t i = 0; i < numbers.size(); ++i)
      object->emplace((*names)[i], PhVariant(numbers[i]));
    return PhVariant(std::move(object));
  }
  case Kind::Tensor: {
    auto tensor = std::make_shared<PhTensor>(shape);
    tensor->setLayout(layout);
    std::ranges::transform(numbers, tensor->floatData(), [](double number) {
      return static_cast<float>(number);
    });
    return PhVariant(std::move(tensor));
  }
  case Kind::Number:
    return PhVariant(numbers.front());
  case Kind::Vector:
    break;
  }
  PhExpressionValue value;
  value.width = static_cast<int>(numbers.size());
  std::ranges::copy(numbers, value.v.begin());
  return value.toVariant();
}

std::shared_ptr<const PhChannels::Names> PhNumericValue::channelNames() const {
  return names ? names : namesOf(kind, count());
}

bool PhNumericValue::isFinite() const {
  return std::ranges::all_of(all(), [](double x) { return std::isfinite(x); });
}

bool PhNumericValue::isLike(const PhNumericValue &other) const {
  return kind == other.kind && count() == other.count() &&
         shape == other.shape &&
         (names == other.names ||
          (names && other.names && *names == *other.names));
}

bool PhNumericValue::turnTowards(const PhNumericValue &other) {
  if (kind != Kind::Rotation || other.kind != Kind::Rotation ||
      std::inner_product(numbers.begin(), numbers.end(), other.numbers.begin(),
                         0.0) >= 0.0)
    return false;
  for (double &number : numbers)
    number = -number;
  return true;
}

PhNumericMatch::PhNumericMatch(std::span<const PhVariant *const> values,
                               PhChannelMatch match) {
  const bool byName = match == PhChannelMatch::Name;
  _sides.resize(values.size());
  for (size_t i = 0; i < values.size(); ++i) {
    Side &side = _sides[i];
    // Turning is nothing that is done number by number.
    if (values[i]->isObjectRef())
      if (auto many = PhNumericValue::from(*values[i]);
          many && many->kind != PhNumericValue::Kind::Rotation)
        side.many = std::move(many);
    if (!side.many)
      side.one = values[i]->toReal();
  }
  // By position a set of one is a number like any other: it goes with every
  // number of a larger one.
  for (const Side &side : _sides)
    if (side.many &&
        (!_lead || (!byName && _lead->count() == 1 && side.many->count() > 1)))
      _lead = &*side.many;
  if (!_lead)
    return;
  const auto wanted = _lead->channelNames();
  for (Side &side : _sides) {
    if (!side.many || &*side.many == _lead)
      continue;
    if (!byName) {
      if (side.many->count() == 1) {
        side.one = side.many->numbers.front();
        side.many.reset();
      }
      continue;
    }
    const auto names = side.many->channelNames();
    if (names == wanted || *names == *wanted)
      continue;
    std::unordered_map<std::string_view, size_t> at;
    for (size_t i = 0; i < names->size(); ++i)
      at.emplace((*names)[i], i);
    side.places.emplace();
    for (const std::string &name : *wanted) {
      const auto found = at.find(name);
      side.places->push_back(found == at.end() ? names->size() : found->second);
    }
  }
}

bool PhNumericMatch::read(size_t index, std::span<double> numbers) const {
  bool complete = true;
  for (size_t i = 0; i < _sides.size(); ++i) {
    const Side &side = _sides[i];
    if (!side.many) {
      numbers[i] = side.one;
      continue;
    }
    const size_t place = side.places ? (*side.places)[index] : index;
    if (place < side.many->count())
      numbers[i] = side.many->numbers[place];
    else
      complete = false;
  }
  return complete;
}

PhVariant PhNumericMatch::answer(std::vector<double> numbers) const {
  if (!_lead)
    return PhVariant(numbers.front());
  PhNumericValue result;
  result.kind = _lead->kind;
  result.names = _lead->names;
  result.shape = _lead->shape;
  result.layout = _lead->layout;
  result.numbers = std::move(numbers);
  return result.toVariant();
}

PH_REGISTRATION {
  PhEnum<PhChannelMatch>("ChannelMatch")
      .module("Graph")
      .value("Position", PhChannelMatch::Position)
      .value("Name", PhChannelMatch::Name);
}
