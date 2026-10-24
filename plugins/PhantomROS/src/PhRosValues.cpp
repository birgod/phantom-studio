#include "PhRosValues.hpp"
#include <cctype>
#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::ordered_json;
using Kind = PhRosValue::Kind;

Json toJsonValue(const PhRosValue &value) {
  switch (value.kind) {
  case Kind::Null:
    return nullptr;
  case Kind::Bool:
    return value.boolean;
  case Kind::Int:
    return value.integer;
  case Kind::UInt:
    return value.unsignedInteger;
  case Kind::Float:
    return value.real;
  case Kind::String:
    return value.text;
  case Kind::Array: {
    Json items = Json::array();
    for (const auto &item : value.items)
      items.push_back(toJsonValue(item));
    return items;
  }
  case Kind::Object: {
    Json object = Json::object();
    for (const auto &[name, field] : value.fields)
      object[name] = toJsonValue(field);
    return object;
  }
  }
  return nullptr;
}

PhRosValue fromJsonValue(const Json &json) {
  switch (json.type()) {
  case Json::value_t::boolean:
    return PhRosValue::ofBool(json.get<bool>());
  case Json::value_t::number_integer:
    return PhRosValue::ofInt(json.get<int64_t>());
  case Json::value_t::number_unsigned:
    return PhRosValue::ofUInt(json.get<uint64_t>());
  case Json::value_t::number_float:
    return PhRosValue::ofFloat(json.get<double>());
  case Json::value_t::string:
    return PhRosValue::ofString(json.get<std::string>());
  case Json::value_t::array: {
    PhRosValue items = PhRosValue::array();
    for (const auto &item : json)
      items.items.push_back(fromJsonValue(item));
    return items;
  }
  case Json::value_t::object: {
    PhRosValue object = PhRosValue::object();
    for (const auto &[name, field] : json.items())
      object.fields.emplace_back(name, fromJsonValue(field));
    return object;
  }
  default:
    return {};
  }
}

// One step of a path: a field's name, or an index into an array.
struct Step {
  std::string name; // empty for an index
  size_t index = 0;
};

// "poses[0].position.z" -> poses, [0], position, z. False for a path with an
// empty name or an index that is not a number.
bool parse(const std::string &path, std::vector<Step> &steps) {
  size_t i = 0;
  while (i < path.size()) {
    if (path[i] == '[') {
      const size_t close = path.find(']', i);
      if (close == std::string::npos || close == i + 1)
        return false;
      const std::string digits = path.substr(i + 1, close - i - 1);
      for (char c : digits)
        if (!std::isdigit(static_cast<unsigned char>(c)))
          return false;
      steps.push_back({{}, std::stoull(digits)});
      i = close + 1;
      if (i < path.size() && path[i] == '.')
        ++i;
      continue;
    }
    const size_t end = path.find_first_of(".[", i);
    const std::string name =
        path.substr(i, end == std::string::npos ? std::string::npos : end - i);
    if (name.empty())
      return false;
    steps.push_back({name, 0});
    if (end == std::string::npos)
      break;
    i = path[end] == '.' ? end + 1 : end;
  }
  return !steps.empty();
}

} // namespace

namespace PhRosValues {

std::string toJson(const PhRosValue &value, bool pretty) {
  return toJsonValue(value).dump(pretty ? 2 : -1);
}

bool fromJson(const std::string &text, PhRosValue &out, std::string &error) {
  Json json = Json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (json.is_discarded()) {
    error = "not JSON: " + text.substr(0, 80);
    return false;
  }
  out = fromJsonValue(json);
  return true;
}

const PhRosValue *find(const PhRosValue &value, const std::string &path) {
  std::vector<Step> steps;
  if (!parse(path, steps))
    return nullptr;
  const PhRosValue *at = &value;
  for (const Step &step : steps) {
    if (!step.name.empty()) {
      if (at->kind != Kind::Object || !(at = at->field(step.name)))
        return nullptr;
    } else {
      if (at->kind != Kind::Array || step.index >= at->items.size())
        return nullptr;
      at = &at->items[step.index];
    }
  }
  return at;
}

bool assign(PhRosValue &value, const std::string &path, PhRosValue field,
            std::string &error) {
  std::vector<Step> steps;
  if (!parse(path, steps)) {
    error = "'" + path + "' is not a field path";
    return false;
  }
  PhRosValue *at = &value;
  for (const Step &step : steps) {
    if (!step.name.empty()) {
      if (at->kind == Kind::Null)
        *at = PhRosValue::object();
      if (at->kind != Kind::Object) {
        error = path + ": " + step.name + " is inside something that is not "
                                          "a message";
        return false;
      }
      PhRosValue *next = nullptr;
      for (auto &[name, child] : at->fields)
        if (name == step.name)
          next = &child;
      if (!next) {
        at->fields.emplace_back(step.name, PhRosValue{});
        next = &at->fields.back().second;
      }
      at = next;
    } else {
      if (at->kind == Kind::Null)
        *at = PhRosValue::array();
      if (at->kind != Kind::Array) {
        error = path + ": indexes something that is not an array";
        return false;
      }
      if (at->items.size() <= step.index)
        at->items.resize(step.index + 1);
      at = &at->items[step.index];
    }
  }
  *at = std::move(field);
  return true;
}

PhVariant toVariant(const PhRosValue &value) {
  switch (value.kind) {
  case Kind::Null:
    return PhVariant();
  case Kind::Bool:
    return PhVariant(value.boolean);
  case Kind::Int:
  case Kind::UInt:
  case Kind::Float:
    // A graph's numbers are doubles.
    return PhVariant(value.asDouble());
  case Kind::String:
    return PhVariant(value.text);
  default:
    return PhVariant(toJson(value));
  }
}

PhRosValue fromVariant(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return {};
  if (value.isBool())
    return PhRosValue::ofBool(value.toBool());
  if (value.isInteger())
    return PhRosValue::ofInt(value.toInteger());
  if (value.isNumeric())
    return PhRosValue::ofFloat(value.toReal());
  return PhRosValue::ofString(value.toString());
}

} // namespace PhRosValues
