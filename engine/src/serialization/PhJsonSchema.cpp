#include "serialization/PhJsonSchema.hpp"

#include <cmath>
#include <format>
#include <regex>

namespace {
using Json = PhArchive;

// Characters, not bytes: a length is what a person counts.
size_t characters(const std::string &text) {
  size_t count = 0;
  for (const char c : text)
    if ((static_cast<unsigned char>(c) & 0xC0) != 0x80)
      ++count;
  return count;
}

bool isType(const Json &value, const std::string &type) {
  if (type == "object")
    return value.isObject();
  if (type == "array")
    return value.isArray();
  if (type == "string")
    return value.isString();
  if (type == "boolean")
    return value.isBool();
  if (type == "null")
    return value.isNull();
  if (type == "number")
    return value.isNumber();
  if (type == "integer")
    return value.isInt() || (value.isDouble() &&
                             std::trunc(value.asDouble()) == value.asDouble());
  return true; // a type this does not know refuses nothing
}

std::string article(const std::string &type) {
  if (type == "object" || type == "array" || type == "integer")
    return "an " + type;
  if (type == "null")
    return "null";
  return "a " + type;
}

std::string at(const std::string &path) {
  return path.empty() ? "" : path + ": ";
}

class Checker {
private:
  const Json &_root;
  int _depth = 0;

public:
  explicit Checker(const Json &root) : _root(root) {}

  // "#/$defs/item" in the same schema; null when it leads nowhere.
  const Json *resolve(const std::string &ref) const {
    if (ref == "#")
      return &_root;
    if (!ref.starts_with("#/"))
      return nullptr;
    const Json *node = &_root;
    size_t start = 2;
    while (node && start <= ref.size()) {
      const size_t end = std::min(ref.find('/', start), ref.size());
      std::string key = ref.substr(start, end - start);
      for (size_t i = 0; (i = key.find("~1", i)) != std::string::npos;)
        key.replace(i, 2, "/");
      for (size_t i = 0; (i = key.find("~0", i)) != std::string::npos;)
        key.replace(i, 2, "~");
      node = node->find(key);
      start = end + 1;
    }
    return node;
  }

  void check(const Json &value, const Json &schema, const std::string &path,
             std::vector<std::string> &issues) {
    if (schema.isBool()) {
      if (!schema.asBool())
        issues.push_back(at(path) + "is not allowed");
      return;
    }
    if (!schema.isObject())
      return;
    // A schema that refers to itself would never end.
    if (++_depth > 64) {
      --_depth;
      return;
    }
    if (const Json *ref = schema.find("$ref"); ref && ref->isString()) {
      if (const Json *target = resolve(ref->asString()))
        check(value, *target, path, issues);
      else
        issues.push_back(at(path) + "the schema's " + ref->asString() +
                         " leads nowhere");
    }

    if (const Json *type = schema.find("type")) {
      std::vector<std::string> types;
      if (type->isString())
        types.push_back(type->asString());
      for (const auto &t :
           type->isArray() ? type->elements() : std::vector<Json>{})
        if (t.isString())
          types.push_back(t.asString());
      bool fits = types.empty();
      for (const auto &t : types)
        fits = fits || isType(value, t);
      if (!fits) {
        std::string expected;
        for (size_t i = 0; i < types.size(); ++i)
          expected += (i == 0 ? "" : " or ") + article(types[i]);
        issues.push_back(at(path) + "should be " + expected + ", not " +
                         value.toJson());
        --_depth;
        return; // the rest would only say the same again
      }
    }
    if (const Json *options = schema.find("enum");
        options && options->isArray()) {
      bool found = false;
      for (const auto &option : options->elements())
        found = found || option == value ||
                (option.isNumber() && value.isNumber() &&
                 option.asDouble() == value.asDouble());
      if (!found) {
        std::string listed;
        for (const auto &option : options->elements())
          listed += (listed.empty() ? "" : ", ") + option.toJson();
        issues.push_back(at(path) + "should be one of " + listed + ", not " +
                         value.toJson());
      }
    }
    if (const Json *constant = schema.find("const");
        constant && !(*constant == value))
      issues.push_back(at(path) + "should be " + constant->toJson());

    if (value.isObject())
      checkObject(value, schema, path, issues);
    else if (value.isArray())
      checkArray(value, schema, path, issues);
    else if (value.isString())
      checkString(value.asString(), schema, path, issues);
    else if (value.isNumber())
      checkNumber(value.asDouble(), schema, path, issues);

    if (const Json *all = schema.find("allOf"); all && all->isArray())
      for (const auto &part : all->elements())
        check(value, part, path, issues);
    for (const char *keyword : {"anyOf", "oneOf"}) {
      const Json *options = schema.find(keyword);
      if (!options || !options->isArray() || options->empty())
        continue;
      size_t fitting = 0;
      for (const auto &option : options->elements()) {
        std::vector<std::string> optionIssues;
        check(value, option, path, optionIssues);
        fitting += optionIssues.empty();
      }
      if (fitting == 0)
        issues.push_back(at(path) + "fits none of the shapes it may have");
      else if (fitting > 1 && std::string(keyword) == "oneOf")
        issues.push_back(at(path) + "fits more than one of the shapes it may "
                                    "have, and should fit exactly one");
    }
    if (const Json *not_ = schema.find("not")) {
      std::vector<std::string> notIssues;
      check(value, *not_, path, notIssues);
      if (notIssues.empty())
        issues.push_back(at(path) + "has a shape it may not have");
    }
    --_depth;
  }

  void checkObject(const Json &value, const Json &schema,
                   const std::string &path, std::vector<std::string> &issues) {
    const Json *properties = schema.find("properties");
    if (const Json *required = schema.find("required");
        required && required->isArray())
      for (const auto &name : required->elements())
        if (name.isString() && !value.has(name.asString()))
          issues.push_back(
              (path.empty() ? name.asString() : path + "." + name.asString()) +
              ": is missing");
    const Json *additional = schema.find("additionalProperties");
    for (const auto &[name, member] : value.members()) {
      const std::string where = path.empty() ? name : path + "." + name;
      if (const Json *property =
              properties ? properties->find(name) : nullptr) {
        check(member, *property, where, issues);
        continue;
      }
      if (!additional)
        continue;
      if (additional->isBool() && !additional->asBool())
        issues.push_back(where + ": is not one of the members it may have");
      else
        check(member, *additional, where, issues);
    }
    const size_t count = value.size();
    if (const Json *min = schema.find("minProperties");
        min && min->isNumber() && count < static_cast<size_t>(min->asInt()))
      issues.push_back(at(path) + std::format("should have at least {} members",
                                              min->asInt()));
    if (const Json *max = schema.find("maxProperties");
        max && max->isNumber() && count > static_cast<size_t>(max->asInt()))
      issues.push_back(at(path) + std::format("should have at most {} members",
                                              max->asInt()));
  }

  void checkArray(const Json &value, const Json &schema,
                  const std::string &path, std::vector<std::string> &issues) {
    const auto &elements = value.elements();
    size_t first = 0;
    if (const Json *prefix = schema.find("prefixItems");
        prefix && prefix->isArray())
      for (; first < prefix->size() && first < elements.size(); ++first)
        check(elements[first], (*prefix)[first],
              path + std::format("[{}]", first), issues);
    if (const Json *items = schema.find("items"))
      for (size_t i = first; i < elements.size(); ++i)
        check(elements[i], *items, path + std::format("[{}]", i), issues);
    if (const Json *min = schema.find("minItems");
        min && min->isNumber() &&
        elements.size() < static_cast<size_t>(min->asInt()))
      issues.push_back(at(path) + std::format("should have at least {} items, "
                                              "not {}",
                                              min->asInt(), elements.size()));
    if (const Json *max = schema.find("maxItems");
        max && max->isNumber() &&
        elements.size() > static_cast<size_t>(max->asInt()))
      issues.push_back(at(path) + std::format("should have at most {} items, "
                                              "not {}",
                                              max->asInt(), elements.size()));
    if (schema.value("uniqueItems", false))
      for (size_t i = 0; i < elements.size(); ++i)
        for (size_t j = i + 1; j < elements.size(); ++j)
          if (elements[i] == elements[j]) {
            issues.push_back(at(path) + std::format("items {} and {} are the "
                                                    "same, and should differ",
                                                    i, j));
            return;
          }
  }

  void checkString(const std::string &text, const Json &schema,
                   const std::string &path, std::vector<std::string> &issues) {
    const size_t length = characters(text);
    if (const Json *min = schema.find("minLength");
        min && min->isNumber() && length < static_cast<size_t>(min->asInt()))
      issues.push_back(at(path) + std::format("should be at least {} "
                                              "characters long",
                                              min->asInt()));
    if (const Json *max = schema.find("maxLength");
        max && max->isNumber() && length > static_cast<size_t>(max->asInt()))
      issues.push_back(at(path) + std::format("should be at most {} "
                                              "characters long",
                                              max->asInt()));
    if (const Json *pattern = schema.find("pattern");
        pattern && pattern->isString()) {
      try {
        if (!std::regex_search(
                text, std::regex(pattern->asString(), std::regex::ECMAScript)))
          issues.push_back(at(path) + "should match " + pattern->asString());
      } catch (const std::regex_error &) {
        // A pattern std::regex cannot read refuses nothing.
      }
    }
  }

  void checkNumber(double number, const Json &schema, const std::string &path,
                   std::vector<std::string> &issues) {
    auto bound = [&](const char *keyword, auto fails, const char *says) {
      if (const Json *limit = schema.find(keyword);
          limit && limit->isNumber() && fails(number, limit->asDouble()))
        issues.push_back(at(path) +
                         std::format("should be {} {}", says, limit->toJson()));
    };
    bound("minimum", [](double n, double l) { return n < l; }, "at least");
    bound("maximum", [](double n, double l) { return n > l; }, "at most");
    bound(
        "exclusiveMinimum", [](double n, double l) { return n <= l; },
        "more than");
    bound(
        "exclusiveMaximum", [](double n, double l) { return n >= l; },
        "less than");
    if (const Json *step = schema.find("multipleOf");
        step && step->isNumber() && step->asDouble() > 0) {
      const double times = number / step->asDouble();
      if (std::abs(times - std::round(times)) > 1e-9)
        issues.push_back(at(path) + "should be a multiple of " +
                         step->toJson());
    }
  }
};
} // namespace

std::vector<std::string> phJsonSchemaIssues(const PhArchive &value,
                                            const PhArchive &schema) {
  std::vector<std::string> issues;
  Checker(schema).check(value, schema, {}, issues);
  return issues;
}

std::string phJsonSchemaError(const std::string &text) {
  bool ok = false;
  std::string error;
  const PhArchive schema =
      PhArchive::parse(text, PhArchive::Format::JSON, &ok, &error);
  if (!ok)
    return "the schema is not JSON: " + error;
  if (!schema.isObject())
    return "the schema should be a JSON object, as {\"type\": \"object\", "
           "\"properties\": {...}}";
  return {};
}
