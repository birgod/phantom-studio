#include "graph/PhGraphValue.hpp"

#include "core/PhDateTime.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhVector.hpp"
#include "ml/PhTensor.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <vector>

namespace {

using List = std::vector<PhVariant>;
using Object = std::map<std::string, PhVariant>;

// "a.b[2].c" -> a, b, 2, c. Nothing when a bracket is not closed.
std::optional<std::vector<std::string>> stepsOf(std::string_view path) {
  if (path.starts_with('$'))
    path.remove_prefix(1);
  std::vector<std::string> steps;
  std::string current;
  const auto finish = [&] {
    if (!current.empty())
      steps.push_back(std::move(current));
    current.clear();
  };
  for (size_t i = 0; i < path.size(); ++i) {
    const char c = path[i];
    if (c == '.') {
      finish();
    } else if (c == '[') {
      const size_t close = path.find(']', i);
      if (close == std::string_view::npos)
        return std::nullopt;
      finish();
      steps.emplace_back(path.substr(i + 1, close - i - 1));
      i = close;
    } else {
      current += c;
    }
  }
  finish();
  return steps;
}

std::optional<PhVariant> stepInto(const PhVariant &value,
                                  const std::string &step) {
  if (const auto object = value.getAs<Object>()) {
    const auto found = object->find(step);
    return found == object->end() ? std::nullopt
                                  : std::optional<PhVariant>(found->second);
  }
  if (const auto channels = value.getAs<PhChannels>()) {
    const auto found = channels->value(step);
    return found ? std::optional<PhVariant>(*found) : std::nullopt;
  }
  if (const auto list = value.getAs<List>()) {
    size_t index = 0;
    const auto [end, error] =
        std::from_chars(step.data(), step.data() + step.size(), index);
    if (error != std::errc() || end != step.data() + step.size() ||
        index >= list->size())
      return std::nullopt;
    return (*list)[index];
  }
  return std::nullopt;
}

} // namespace

bool phIsStructured(const PhVariant &value) {
  return value.isObjectRef() && (value.getAs<Object>() || value.getAs<List>() ||
                                 value.getAs<PhChannels>());
}

std::optional<PhVariant> phValueFromJson(std::string_view json) {
  bool ok = false;
  const PhArchive document = PhArchive::fromJson(json, &ok);
  if (!ok)
    return std::nullopt;
  return document.toVariant();
}

PhArchive phValueToArchive(const PhVariant &value) {
  if (const auto channels = value.getAs<PhChannels>()) {
    PhArchive object = PhArchive::object();
    for (size_t i = 0; i < channels->size(); ++i)
      object.members().emplace_back((*channels->names())[i],
                                    PhArchive(channels->values()[i]));
    return object;
  }
  return value.isValid() ? PhArchive::fromVariant(value) : PhArchive();
}

std::string phValueText(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return {};
  if (value.isNumeric() && !value.isBool()) {
    if (value.isInteger())
      return value.toString();
    const double d = value.toReal();
    if (std::isfinite(d) && d == std::floor(d) && std::abs(d) < 1e15)
      return std::to_string(static_cast<long long>(d));
    return std::format("{}", d);
  }
  if (const auto when = value.getAs<PhDateTime>())
    return when->toIso8601();
  return phIsStructured(value) ? phValueToArchive(value).toJson()
                               : value.toString();
}

std::string phValueJson(const PhVariant &value) {
  // JSON has no word for a number that is not finite.
  if (value.isReal() && !std::isfinite(value.toReal()))
    return "null";
  if (value.isNumeric() && !value.isBool())
    return phValueText(value);
  return phValueToArchive(value).toJson();
}

PhVariant phValueForPin(const PhVariant &value, std::string_view dataType) {
  if (!value.isObjectRef())
    return value;
  if (dataType == "string")
    return phIsStructured(value) ? PhVariant(phValueText(value)) : value;
  if (dataType == "json") {
    if (const auto tensor = value.getAs<PhTensor>()) {
      const auto numbers =
          tensor->rank() == 1 ? PhChannels::numbersOf(*tensor) : std::nullopt;
      return numbers ? PhVariant(std::make_shared<List>(numbers->begin(),
                                                        numbers->end()))
                     : value;
    }
    const auto channels = value.getAs<PhChannels>();
    if (!channels)
      return value;
    auto object = std::make_shared<Object>();
    for (size_t i = 0; i < channels->size(); ++i)
      object->emplace((*channels->names())[i],
                      PhVariant(channels->values()[i]));
    return PhVariant(std::move(object));
  }
  if (dataType == "number") {
    const auto numbers = PhNumericValue::from(value);
    return numbers
               ? PhVariant(numbers->count() ? numbers->numbers.front() : 0.0)
               : value;
  }
  if (dataType == "tensor") {
    if (value.getAs<PhTensor>())
      return value;
    auto numbers = PhNumericValue::from(value);
    if (!numbers || numbers->count() == 0)
      return value;
    numbers->kind = PhNumericValue::Kind::Tensor;
    numbers->shape = {static_cast<int64_t>(numbers->count())};
    return numbers->toVariant();
  }
  if (dataType == "vec2" || dataType == "vec3") {
    const size_t wide = dataType == "vec2" ? 2 : 3;
    auto numbers = PhNumericValue::from(value);
    // One too short has no place to stand for.
    if (!numbers || numbers->count() < wide ||
        numbers->kind == PhNumericValue::Kind::Rotation ||
        (numbers->kind == PhNumericValue::Kind::Vector &&
         numbers->count() == wide))
      return value;
    numbers->kind = PhNumericValue::Kind::Vector;
    numbers->numbers.resize(wide);
    return numbers->toVariant();
  }
  return value;
}

std::optional<PhVariant> phValueAt(const PhVariant &value,
                                   std::string_view path) {
  const auto steps = stepsOf(path);
  if (!steps || !value.isValid())
    return std::nullopt;
  if (steps->empty())
    return value;
  std::optional<PhVariant> at = value;
  if (value.isString())
    at = phValueFromJson(value.toString());
  for (const auto &step : *steps) {
    if (!at)
      return std::nullopt;
    at = stepInto(*at, step);
  }
  return at;
}
