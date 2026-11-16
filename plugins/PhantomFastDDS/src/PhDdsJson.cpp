#include "PhDdsJson.hpp"

#include <cmath>
#include <cstdlib>
#include <sstream>
#include <variant>
#include <vector>

#include <fastdds/dds/xtypes/dynamic_types/DynamicDataFactory.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicTypeMember.hpp>
#include <fastdds/dds/xtypes/dynamic_types/MemberDescriptor.hpp>
#include <fastdds/dds/xtypes/dynamic_types/TypeDescriptor.hpp>
#include <fastdds/dds/xtypes/utils.hpp>

using namespace eprosima::fastdds::dds;

namespace PhDdsJson {
namespace {

constexpr auto kFormat = DynamicDataJsonFormat::OMG;

TypeDescriptor::_ref_type descriptorOf(const DynamicType::_ref_type &type) {
  TypeDescriptor::_ref_type descriptor{traits<TypeDescriptor>::make_shared()};
  if (!type || type->get_descriptor(descriptor) != RETCODE_OK)
    return nullptr;
  return descriptor;
}

// Through any typedefs to what the value is.
DynamicType::_ref_type resolved(DynamicType::_ref_type type) {
  while (type && type->get_kind() == TK_ALIAS) {
    auto descriptor = descriptorOf(type);
    if (!descriptor)
      break;
    type = descriptor->base_type();
  }
  return type;
}

DynamicType::_ref_type memberType(const DynamicTypeMember::_ref_type &member) {
  MemberDescriptor::_ref_type descriptor{
      traits<MemberDescriptor>::make_shared()};
  if (!member || member->get_descriptor(descriptor) != RETCODE_OK)
    return nullptr;
  return descriptor->type();
}

bool isIntegral(TypeKind kind) {
  switch (kind) {
  case TK_BYTE:
  case TK_INT8:
  case TK_INT16:
  case TK_INT32:
  case TK_INT64:
  case TK_UINT8:
  case TK_UINT16:
  case TK_UINT32:
  case TK_UINT64:
    return true;
  default:
    return false;
  }
}

bool isReal(TypeKind kind) {
  return kind == TK_FLOAT32 || kind == TK_FLOAT64 || kind == TK_FLOAT128;
}

// A string wired into a pin that wants a list or a structure: JSON text.
bool parseText(nlohmann::json &value) {
  if (!value.is_string())
    return true;
  auto parsed = nlohmann::json::parse(value.get<std::string>(), nullptr,
                                      /*allow_exceptions=*/false);
  if (parsed.is_discarded())
    return false;
  value = std::move(parsed);
  return true;
}

std::string where(const std::string &path) {
  return path.empty() ? std::string("the message") : "\"" + path + "\"";
}

// Fills in what `value` leaves out from `fallback` (the type's defaults) and
// turns what a pin carries into what the member is, so Fast DDS's strict
// reader takes it.
bool complete(nlohmann::json &value, const DynamicType::_ref_type &declared,
              const nlohmann::json &fallback, const std::string &path,
              std::string &error) {
  const DynamicType::_ref_type type = resolved(declared);
  if (!type)
    return true;
  const TypeKind kind = type->get_kind();

  if (kind == TK_STRUCTURE) {
    if (value.is_null()) {
      value = fallback.is_object() ? fallback : defaults(type);
      return true;
    }
    if (!parseText(value) || !value.is_object()) {
      error = where(path) + " should be an object";
      return false;
    }
    DynamicTypeMembersByName members;
    if (type->get_all_members_by_name(members) != RETCODE_OK) {
      error = "cannot read the members of " + type->get_name().to_string();
      return false;
    }
    for (auto it = value.begin(); it != value.end(); ++it)
      if (!members.count(it.key())) {
        error = "no member \"" + it.key() + "\" in " +
                type->get_name().to_string() +
                (path.empty() ? "" : " (at \"" + path + "\")");
        return false;
      }
    const nlohmann::json own = fallback.is_object() ? fallback : defaults(type);
    for (const auto &[name, member] : members) {
      const std::string key = name.to_string();
      const std::string inner = path.empty() ? key : path + "." + key;
      const nlohmann::json base =
          own.contains(key) ? own.at(key) : nlohmann::json();
      if (!value.contains(key)) {
        // Nothing to make it from (an optional member, say): the reader's
        // own default.
        if (base.is_null() && !own.contains(key))
          continue;
        value[key] = base;
        continue;
      }
      if (!complete(value[key], memberType(member), base, inner, error))
        return false;
    }
    return true;
  }

  if (kind == TK_SEQUENCE || kind == TK_ARRAY) {
    if (value.is_null()) {
      value = fallback.is_array() ? fallback : nlohmann::json::array();
      return true;
    }
    if (!parseText(value) || !value.is_array()) {
      error = where(path) + " should be a list";
      return false;
    }
    auto descriptor = descriptorOf(type);
    const DynamicType::_ref_type element =
        descriptor ? descriptor->element_type() : nullptr;
    // A fixed array a list too short for: the rest at their defaults.
    if (kind == TK_ARRAY && fallback.is_array())
      for (size_t i = value.size(); i < fallback.size(); ++i)
        value.push_back(fallback[i]);
    const nlohmann::json elementDefault = defaults(resolved(element));
    for (size_t i = 0; i < value.size(); ++i) {
      const nlohmann::json &base = fallback.is_array() && i < fallback.size()
                                       ? fallback[i]
                                       : elementDefault;
      if (!complete(value[i], element, base,
                    path + "[" + std::to_string(i) + "]", error))
        return false;
    }
    return true;
  }

  if (value.is_null()) {
    value = fallback;
    return true;
  }

  if (kind == TK_ENUM) {
    DynamicTypeMembersByName literals;
    type->get_all_members_by_name(literals);
    // By its name without the scope an IDL parser may give it
    // ("RUNNING" for "phtest::RUNNING").
    if (value.is_string()) {
      const std::string text = value.get<std::string>();
      if (literals.count(text))
        return true;
      for (const auto &[name, literal] : literals) {
        const std::string full = name.to_string();
        if (full.size() > text.size() + 2 && full.ends_with("::" + text)) {
          value = full;
          return true;
        }
      }
      error = where(path) + ": no literal \"" + text + "\" in " +
              type->get_name().to_string();
      return false;
    }
    // By its value as well as by its name.
    if (value.is_number_integer()) {
      const auto wanted = value.get<int64_t>();
      for (const auto &[name, literal] : literals) {
        MemberDescriptor::_ref_type descriptor{
            traits<MemberDescriptor>::make_shared()};
        if (literal->get_descriptor(descriptor) == RETCODE_OK &&
            std::to_string(wanted) == descriptor->literal_value()) {
          value = name.to_string();
          return true;
        }
      }
      error = where(path) + ": no literal " + std::to_string(wanted) + " in " +
              type->get_name().to_string();
      return false;
    }
    return true;
  }

  if (kind == TK_BOOLEAN) {
    if (value.is_number())
      value = value.get<double>() != 0.0;
    else if (value.is_string())
      value =
          value.get<std::string>() == "true" || value.get<std::string>() == "1";
    return true;
  }

  if (isIntegral(kind) || isReal(kind)) {
    if (value.is_boolean())
      value = value.get<bool>() ? 1 : 0;
    else if (value.is_string()) {
      const std::string text = value.get<std::string>();
      char *end = nullptr;
      const double number = std::strtod(text.c_str(), &end);
      if (text.empty() || *end != '\0') {
        error = where(path) + " should be a number, not \"" + text + "\"";
        return false;
      }
      value = number;
    }
    if (isIntegral(kind) && value.is_number_float())
      value = static_cast<int64_t>(std::llround(value.get<double>()));
    return true;
  }

  if (kind == TK_STRING8 || kind == TK_STRING16) {
    if (!value.is_string())
      value = value.dump();
    return true;
  }

  return true;
}

using Step = std::variant<std::string, size_t>;

bool parsePath(const std::string &path, std::vector<Step> &steps) {
  std::string name;
  for (size_t i = 0; i < path.size(); ++i) {
    const char c = path[i];
    if (c == '.' || c == '[') {
      if (!name.empty())
        steps.emplace_back(std::move(name));
      name.clear();
      if (c == '[') {
        const size_t close = path.find(']', i);
        if (close == std::string::npos)
          return false;
        const std::string index = path.substr(i + 1, close - i - 1);
        if (index.empty() ||
            index.find_first_not_of("0123456789") != std::string::npos)
          return false;
        steps.emplace_back(static_cast<size_t>(std::stoull(index)));
        i = close;
      }
    } else {
      name += c;
    }
  }
  if (!name.empty())
    steps.emplace_back(std::move(name));
  return !steps.empty();
}

} // namespace

bool toJson(const DynamicData::_ref_type &data, nlohmann::json &out,
            std::string &error) {
  std::ostringstream text;
  if (!data || json_serialize(data, kFormat, text) != RETCODE_OK) {
    error = "cannot write the sample as JSON";
    return false;
  }
  out = nlohmann::json::parse(text.str(), nullptr, /*allow_exceptions=*/false);
  if (out.is_discarded()) {
    error = "Fast DDS wrote JSON that does not parse";
    return false;
  }
  return true;
}

bool fromJson(const nlohmann::json &json, const DynamicType::_ref_type &type,
              DynamicData::_ref_type &out, std::string &error) {
  out = nullptr;
  if (!type || type->get_kind() != TK_STRUCTURE) {
    error = "only a structure can be a sample";
    return false;
  }
  nlohmann::json whole = json.is_null() || (json.is_object() && json.empty())
                             ? defaults(type)
                             : json;
  if (!complete(whole, type, defaults(type), std::string(), error))
    return false;
  if (json_deserialize(whole.dump(), type, kFormat, out) != RETCODE_OK ||
      !out) {
    out = nullptr;
    error = "the message does not fit " + type->get_name().to_string();
    return false;
  }
  return true;
}

nlohmann::json defaults(const DynamicType::_ref_type &type) {
  const DynamicType::_ref_type plain = resolved(type);
  if (!plain || plain->get_kind() != TK_STRUCTURE)
    return nullptr;
  DynamicData::_ref_type data =
      DynamicDataFactory::get_instance()->create_data(plain);
  nlohmann::json json;
  std::string ignored;
  if (!data || !toJson(data, json, ignored))
    json = nullptr;
  if (data)
    DynamicDataFactory::get_instance()->delete_data(data);
  return json;
}

const nlohmann::json *find(const nlohmann::json &json,
                           const std::string &path) {
  std::vector<Step> steps;
  if (!parsePath(path, steps))
    return nullptr;
  const nlohmann::json *at = &json;
  for (const Step &step : steps) {
    if (const auto *name = std::get_if<std::string>(&step)) {
      if (!at->is_object() || !at->contains(*name))
        return nullptr;
      at = &at->at(*name);
    } else {
      const size_t index = std::get<size_t>(step);
      if (!at->is_array() || index >= at->size())
        return nullptr;
      at = &at->at(index);
    }
  }
  return at;
}

bool assign(nlohmann::json &json, const std::string &path, nlohmann::json value,
            std::string &error) {
  std::vector<Step> steps;
  if (!parsePath(path, steps)) {
    error = "\"" + path + "\" is not a field path";
    return false;
  }
  nlohmann::json *at = &json;
  for (const Step &step : steps) {
    if (const auto *name = std::get_if<std::string>(&step)) {
      if (at->is_null())
        *at = nlohmann::json::object();
      if (!at->is_object()) {
        error = "\"" + path +
                "\" goes through something that is not an "
                "object";
        return false;
      }
      at = &(*at)[*name];
    } else {
      const size_t index = std::get<size_t>(step);
      if (at->is_null())
        *at = nlohmann::json::array();
      if (!at->is_array()) {
        error = "\"" + path + "\" indexes something that is not a list";
        return false;
      }
      while (at->size() <= index)
        at->push_back(nullptr);
      at = &(*at)[index];
    }
  }
  *at = std::move(value);
  return true;
}

PhVariant toVariant(const nlohmann::json &value) {
  switch (value.type()) {
  case nlohmann::json::value_t::boolean:
    return PhVariant(value.get<bool>());
  case nlohmann::json::value_t::number_integer:
    return PhVariant(value.get<int64_t>());
  case nlohmann::json::value_t::number_unsigned:
    return PhVariant(value.get<uint64_t>());
  case nlohmann::json::value_t::number_float:
    return PhVariant(value.get<double>());
  case nlohmann::json::value_t::string:
    return PhVariant(value.get<std::string>());
  case nlohmann::json::value_t::null:
  case nlohmann::json::value_t::discarded:
    return PhVariant();
  default:
    return PhVariant(value.dump());
  }
}

nlohmann::json fromVariant(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return nullptr;
  if (value.isBool())
    return value.toBool();
  if (value.isInteger())
    return value.toInt64();
  if (value.isReal())
    return value.toDouble();
  return value.toString();
}

} // namespace PhDdsJson
