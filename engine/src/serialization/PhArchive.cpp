#include "serialization/PhArchive.hpp"

#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <charconv>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>

#include <nlohmann/json.hpp>
#include <pugixml.hpp>
#include <toml++/toml.hpp>
#include <yaml-cpp/yaml.h>

namespace {

const PhArchive &nullArchive() {
  static const PhArchive null;
  return null;
}

// An Int past INT64_MAX (which asInt() reads as INT64_MAX), whole.
std::optional<uint64_t> bigUnsigned(const PhArchive &a) {
  if (!a.isInt() || a.asInt() != std::numeric_limits<int64_t>::max())
    return std::nullopt;
  const uint64_t value = a.as<uint64_t>();
  if (value <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
    return std::nullopt;
  return value;
}

} // namespace

PhArchive PhArchive::object() {
  PhArchive a;
  a._value = std::vector<Member>{};
  return a;
}

PhArchive PhArchive::array() {
  PhArchive a;
  a._value = std::vector<PhArchive>{};
  return a;
}

PhArchive PhArchive::object(std::initializer_list<Member> members) {
  PhArchive a;
  a._value = std::vector<Member>(members);
  return a;
}

PhArchive PhArchive::array(std::initializer_list<PhArchive> elements) {
  PhArchive a;
  a._value = std::vector<PhArchive>(elements);
  return a;
}

PhArchive::Type PhArchive::type() const {
  switch (_value.index()) {
  case 1:
    return Type::Bool;
  case 2:
    return Type::Int;
  case 3:
    return Type::Double;
  case 4:
    return Type::String;
  case 5:
    return Type::Array;
  case 6:
    return Type::Object;
  case 7:
    return Type::Int;
  default:
    return Type::Null;
  }
}

bool PhArchive::asBool(bool def) const {
  if (auto *v = std::get_if<bool>(&_value))
    return *v;
  if (auto *v = std::get_if<int64_t>(&_value))
    return *v != 0;
  if (std::holds_alternative<uint64_t>(_value))
    return true; // past INT64_MAX: not zero
  return def;
}

int64_t PhArchive::asInt(int64_t def) const {
  if (auto *v = std::get_if<int64_t>(&_value))
    return *v;
  if (std::holds_alternative<uint64_t>(_value))
    return std::numeric_limits<int64_t>::max();
  if (auto *v = std::get_if<double>(&_value))
    return static_cast<int64_t>(*v);
  if (auto *v = std::get_if<bool>(&_value))
    return *v ? 1 : 0;
  return def;
}

double PhArchive::asDouble(double def) const {
  if (auto *v = std::get_if<double>(&_value))
    return *v;
  if (auto *v = std::get_if<int64_t>(&_value))
    return static_cast<double>(*v);
  if (auto *v = std::get_if<uint64_t>(&_value))
    return static_cast<double>(*v);
  return def;
}

std::string PhArchive::asString(std::string def) const {
  if (auto *v = std::get_if<std::string>(&_value))
    return *v;
  return def;
}

PhArchive &PhArchive::operator[](const std::string &key) {
  if (!std::holds_alternative<std::vector<Member>>(_value))
    _value = std::vector<Member>{};
  auto &members = std::get<std::vector<Member>>(_value);
  for (auto &m : members)
    if (m.first == key)
      return m.second;
  members.emplace_back(key, PhArchive{});
  return members.back().second;
}

const PhArchive &PhArchive::operator[](const std::string &key) const {
  const PhArchive *member = find(key);
  return member ? *member : nullArchive();
}

const PhArchive *PhArchive::find(const std::string &key) const {
  if (auto *members = std::get_if<std::vector<Member>>(&_value))
    for (const auto &m : *members)
      if (m.first == key)
        return &m.second;
  return nullptr;
}

bool PhArchive::has(const std::string &key) const {
  return find(key) != nullptr;
}

void PhArchive::remove(const std::string &key) {
  if (auto *members = std::get_if<std::vector<Member>>(&_value))
    std::erase_if(*members, [&](const Member &m) { return m.first == key; });
}

std::vector<PhArchive::Member> &PhArchive::members() & {
  if (!std::holds_alternative<std::vector<Member>>(_value))
    _value = std::vector<Member>{};
  return std::get<std::vector<Member>>(_value);
}

const std::vector<PhArchive::Member> &PhArchive::members() const & {
  static const std::vector<Member> empty;
  if (auto *m = std::get_if<std::vector<Member>>(&_value))
    return *m;
  return empty;
}

void PhArchive::push(PhArchive node) {
  if (!std::holds_alternative<std::vector<PhArchive>>(_value))
    _value = std::vector<PhArchive>{};
  std::get<std::vector<PhArchive>>(_value).push_back(std::move(node));
}

PhArchive &PhArchive::operator[](size_t index) {
  std::vector<PhArchive> &items = elements();
  if (index >= items.size())
    items.resize(index + 1);
  return items[index];
}

const PhArchive &PhArchive::operator[](size_t index) const {
  const std::vector<PhArchive> &items = elements();
  return index < items.size() ? items[index] : nullArchive();
}

std::vector<PhArchive> &PhArchive::elements() & {
  if (!std::holds_alternative<std::vector<PhArchive>>(_value))
    _value = std::vector<PhArchive>{};
  return std::get<std::vector<PhArchive>>(_value);
}

const std::vector<PhArchive> &PhArchive::elements() const & {
  static const std::vector<PhArchive> empty;
  if (auto *e = std::get_if<std::vector<PhArchive>>(&_value))
    return *e;
  return empty;
}

size_t PhArchive::size() const {
  if (auto *e = std::get_if<std::vector<PhArchive>>(&_value))
    return e->size();
  if (auto *m = std::get_if<std::vector<Member>>(&_value))
    return m->size();
  return 0;
}

namespace {

// ---- JSON ----
// ordered_json, so members come out in the order the archive holds them and
// come in in the order the text has them: a parsed archive compares equal to
// the one that was dumped, and a schema's properties stay in their order.
using Json = nlohmann::ordered_json;

Json toNlohmann(const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    return a.asBool();
  case PhArchive::Type::Int:
    if (const auto big = bigUnsigned(a))
      return *big;
    return a.asInt();
  case PhArchive::Type::Double:
    return a.asDouble();
  case PhArchive::Type::String:
    return a.asString();
  case PhArchive::Type::Array: {
    Json arr = Json::array();
    for (const auto &e : a.elements())
      arr.push_back(toNlohmann(e));
    return arr;
  }
  case PhArchive::Type::Object: {
    Json obj = Json::object();
    for (const auto &[k, v] : a.members())
      obj[k] = toNlohmann(v);
    return obj;
  }
  default:
    return nullptr;
  }
}

PhArchive fromNlohmann(const Json &j) {
  switch (j.type()) {
  case Json::value_t::boolean:
    return PhArchive(j.get<bool>());
  case Json::value_t::number_integer:
    return PhArchive(j.get<int64_t>());
  case Json::value_t::number_unsigned:
    return PhArchive(j.get<uint64_t>());
  case Json::value_t::number_float:
    return PhArchive(j.get<double>());
  case Json::value_t::string:
    return PhArchive(j.get<std::string>());
  case Json::value_t::array: {
    PhArchive a = PhArchive::array();
    a.elements().reserve(j.size());
    for (const auto &e : j)
      a.push(fromNlohmann(e));
    return a;
  }
  case Json::value_t::object: {
    PhArchive a = PhArchive::object();
    auto &members = a.members();
    members.reserve(j.size());
    for (auto it = j.begin(); it != j.end(); ++it)
      members.emplace_back(it.key(), fromNlohmann(it.value()));
    return a;
  }
  default:
    return PhArchive{};
  }
}

// Lists and objects in one another: each takes some of the stack to be read,
// written or walked, and a few kilobytes of brackets would use up all of it.
constexpr int kMostNestedJson = 512;
constexpr const char *kTooDeep = "it is nested too deeply";

bool isTooDeep(std::string_view text) {
  int depth = 0;
  bool isText = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (isText) {
      if (c == '\\')
        ++i;
      else if (c == '"')
        isText = false;
    } else if (c == '"') {
      isText = true;
    } else if (c == '[' || c == '{') {
      if (++depth > kMostNestedJson)
        return true;
    } else if (c == ']' || c == '}') {
      --depth;
    }
  }
  return false;
}

std::string dumpJson(const PhArchive &a, int indent) {
  return toNlohmann(a).dump(indent, ' ', false, Json::error_handler_t::replace);
}

// Untyped values, both ways. The depth guards against a list that holds
// itself, which a shared std::vector<PhVariant> can.
constexpr int kMaxVariantDepth = 64;

PhArchive archiveOf(const PhVariant &value, int depth) {
  if (!value.isValid() || value.isNull() || depth > kMaxVariantDepth)
    return {};
  if (value.isBool())
    return value.toBool();
  if (value.isUInt64())
    return value.toUInt64();
  if (value.isInteger())
    return value.toInt64();
  if (value.isReal())
    return value.toDouble();
  if (value.isString())
    return value.toString();
  if (!value.isObjectRef() && !value.isRawRef())
    return {};

  if (auto values = value.getAs<std::vector<PhVariant>>()) {
    PhArchive a = PhArchive::array();
    a.elements().reserve(values->size());
    for (const auto &item : *values)
      a.push(archiveOf(item, depth + 1));
    return a;
  }
  if (auto values = value.getAs<std::map<std::string, PhVariant>>()) {
    PhArchive a = PhArchive::object();
    for (const auto &[key, item] : *values)
      a.members().emplace_back(key, archiveOf(item, depth + 1));
    return a;
  }

  PhTypeInfo *type = PhTypeRegistry::findType(&value.typeInfo());
  void *ptr = value.rawPtr();
  if (!ptr)
    ptr = value.objectRef().get();
  if (!type || !ptr || !type->isContainer())
    return {};
  const PhContainerInfo *container = type->containerInfo();
  if (container->type() == PhContainerType::Associative) {
    PhArchive a = PhArchive::object();
    for (const PhVariant &key : container->getKeys(ptr))
      a.members().emplace_back(
          key.toString(), archiveOf(container->getValue(ptr, key), depth + 1));
    return a;
  }
  PhArchive a = PhArchive::array();
  for (const PhVariant &item : container->toVector(ptr))
    a.push(archiveOf(item, depth + 1));
  return a;
}

// ---- YAML ----

// Whether text written plainly would read back as something else ("0", "yes",
// "1.5", ""): such text is written quoted, which reads as text.
bool readsAsOtherThanText(const std::string &text) {
  if (text.empty())
    return true;
  YAML::Node plain;
  try {
    plain = YAML::Load(text);
  } catch (...) {
    return true;
  }
  if (!plain.IsScalar())
    return true;
  try {
    plain.as<bool>();
    return true;
  } catch (...) {
  }
  try {
    plain.as<double>();
    return true;
  } catch (...) {
  }
  return plain.as<std::string>() != text;
}

void emitYamlText(YAML::Emitter &out, const std::string &text) {
  if (readsAsOtherThanText(text))
    out << YAML::DoubleQuoted;
  out << text;
}

void emitYaml(YAML::Emitter &out, const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    out << a.asBool();
    return;
  case PhArchive::Type::Int:
    if (const auto big = bigUnsigned(a))
      out << *big;
    else
      out << a.asInt();
    return;
  case PhArchive::Type::Double: {
    // A whole one keeps its point: "0" would read back as an int.
    std::string text = YAML::Node(a.asDouble()).Scalar();
    if (text.find_first_of(".eEnN") == std::string::npos)
      text += ".0";
    out << text;
    return;
  }
  case PhArchive::Type::String:
    emitYamlText(out, a.asString());
    return;
  case PhArchive::Type::Array:
    out << YAML::BeginSeq;
    for (const auto &e : a.elements())
      emitYaml(out, e);
    out << YAML::EndSeq;
    return;
  case PhArchive::Type::Object:
    out << YAML::BeginMap;
    for (const auto &[k, v] : a.members()) {
      out << YAML::Key;
      emitYamlText(out, k);
      out << YAML::Value;
      emitYaml(out, v);
    }
    out << YAML::EndMap;
    return;
  default:
    out << YAML::Null;
    return;
  }
}

template <typename T> std::optional<T> yamlAs(const YAML::Node &n) {
  T value{};
  return YAML::convert<T>::decode(n, value) ? std::optional<T>(value)
                                            : std::nullopt;
}

// Text not quoted: what it looks like, as yaml-cpp has it. Its Node::as throws
// for each thing the text is not, which was most of the time a scene took to
// be read; and the numbers a scene is full of need none of its streams.
PhArchive fromPlainYaml(const YAML::Node &n) {
  const std::string &text = n.Scalar();
  const char *begin = text.data(), *end = begin + text.size();
  const char first = text.empty() ? '\0' : *begin;
  const bool isLetter =
      (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z');
  if (isLetter) {
    // No number begins with one.
    if (const auto value = yamlAs<bool>(n))
      return PhArchive(*value);
    return PhArchive(text);
  }

  const char *digits = begin + (first == '-' ? 1 : 0);
  size_t whole = 0;
  while (digits + whole < end && digits[whole] >= '0' && digits[whole] <= '9')
    ++whole;
  // In base ten: one that begins with a 0 can be in another.
  if (whole > 0 && (*digits != '0' || whole == 1)) {
    if (digits + whole == end) {
      int64_t value = 0;
      if (std::from_chars(begin, end, value).ec == std::errc{})
        return PhArchive(value);
    } else if (digits[whole] == '.' || digits[whole] == 'e') {
      double value = 0.0;
      const auto read = std::from_chars(begin, end, value);
      if (read.ec == std::errc{} && read.ptr == end)
        return PhArchive(value);
    }
  }

  if (const auto value = yamlAs<bool>(n))
    return PhArchive(*value);
  if (const auto value = yamlAs<int64_t>(n))
    return PhArchive(*value);
  if (const auto value = yamlAs<uint64_t>(n))
    return PhArchive(*value);
  if (const auto value = yamlAs<double>(n))
    return PhArchive(*value);
  return PhArchive(text);
}

PhArchive fromYaml(const YAML::Node &n) {
  switch (n.Type()) {
  case YAML::NodeType::Scalar:
    // Quoted: text, whatever it looks like.
    return n.Tag() == "!" ? PhArchive(n.Scalar()) : fromPlainYaml(n);
  case YAML::NodeType::Sequence: {
    PhArchive a = PhArchive::array();
    for (const auto &e : n)
      a.push(fromYaml(e));
    return a;
  }
  case YAML::NodeType::Map: {
    PhArchive a = PhArchive::object();
    for (const auto &kv : n)
      a[kv.first.as<std::string>()] = fromYaml(kv.second);
    return a;
  }
  default:
    return PhArchive{};
  }
}

// ---- TOML ----
void tomlInsert(toml::table &tbl, const std::string &key, const PhArchive &a);

void tomlPush(toml::array &arr, const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    arr.push_back(a.asBool());
    return;
  case PhArchive::Type::Int:
    // TOML's integers stop at INT64_MAX: past it, a float.
    if (bigUnsigned(a))
      arr.push_back(a.asDouble());
    else
      arr.push_back(a.asInt());
    return;
  case PhArchive::Type::Double:
    arr.push_back(a.asDouble());
    return;
  case PhArchive::Type::String:
    arr.push_back(a.asString());
    return;
  case PhArchive::Type::Array: {
    toml::array sub;
    for (const auto &e : a.elements())
      tomlPush(sub, e);
    arr.push_back(std::move(sub));
    return;
  }
  case PhArchive::Type::Object: {
    toml::table sub;
    for (const auto &[k, v] : a.members())
      tomlInsert(sub, k, v);
    arr.push_back(std::move(sub));
    return;
  }
  default:
    return;
  }
}

void tomlInsert(toml::table &tbl, const std::string &key, const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    tbl.insert_or_assign(key, a.asBool());
    return;
  case PhArchive::Type::Int:
    if (bigUnsigned(a))
      tbl.insert_or_assign(key, a.asDouble()); // as above
    else
      tbl.insert_or_assign(key, a.asInt());
    return;
  case PhArchive::Type::Double:
    tbl.insert_or_assign(key, a.asDouble());
    return;
  case PhArchive::Type::String:
    tbl.insert_or_assign(key, a.asString());
    return;
  case PhArchive::Type::Array: {
    toml::array arr;
    for (const auto &e : a.elements())
      tomlPush(arr, e);
    tbl.insert_or_assign(key, std::move(arr));
    return;
  }
  case PhArchive::Type::Object: {
    toml::table sub;
    for (const auto &[k, v] : a.members())
      tomlInsert(sub, k, v);
    tbl.insert_or_assign(key, std::move(sub));
    return;
  }
  default:
    return;
  }
}

toml::table toTomlTable(const PhArchive &a) {
  toml::table tbl;
  if (a.isObject())
    for (const auto &[k, v] : a.members())
      tomlInsert(tbl, k, v);
  return tbl;
}

PhArchive fromToml(const toml::node &n) {
  if (n.is_boolean())
    return PhArchive(n.as_boolean()->get());
  if (n.is_integer())
    return PhArchive(static_cast<int64_t>(n.as_integer()->get()));
  if (n.is_floating_point())
    return PhArchive(n.as_floating_point()->get());
  if (n.is_string())
    return PhArchive(std::string(n.as_string()->get()));
  if (n.is_table()) {
    PhArchive a = PhArchive::object();
    for (auto &&[k, v] : *n.as_table())
      a[std::string(k.str())] = fromToml(v);
    return a;
  }
  if (n.is_array()) {
    PhArchive a = PhArchive::array();
    for (const auto &e : *n.as_array())
      a.push(fromToml(e));
    return a;
  }
  return PhArchive{};
}

// ---- XML ----
// XML has no native type or array/object distinction, so each element carries a
// "t" attribute recording the PhArchive type. Objects map member -> child
// element named by key; arrays map element -> repeated <item> children. Foreign
// XML without "t" attributes is still readable via structural inference.
const char *xmlTypeCode(PhArchive::Type t) {
  switch (t) {
  case PhArchive::Type::Bool:
    return "bool";
  case PhArchive::Type::Int:
    return "int";
  case PhArchive::Type::Double:
    return "double";
  case PhArchive::Type::String:
    return "str";
  case PhArchive::Type::Array:
    return "arr";
  case PhArchive::Type::Object:
    return "obj";
  default:
    return "null";
  }
}

void toXml(pugi::xml_node elem, const PhArchive &a) {
  elem.append_attribute("t").set_value(xmlTypeCode(a.type()));
  switch (a.type()) {
  case PhArchive::Type::Bool:
    elem.text().set(a.asBool());
    break;
  case PhArchive::Type::Int:
    if (const auto big = bigUnsigned(a))
      elem.text().set(static_cast<unsigned long long>(*big));
    else
      elem.text().set(static_cast<long long>(a.asInt()));
    break;
  case PhArchive::Type::Double:
    elem.text().set(a.asDouble());
    break;
  case PhArchive::Type::String:
    elem.text().set(a.asString().c_str());
    break;
  case PhArchive::Type::Array:
    for (const auto &e : a.elements())
      toXml(elem.append_child("item"), e);
    break;
  case PhArchive::Type::Object:
    for (const auto &[k, v] : a.members())
      toXml(elem.append_child(k.c_str()), v);
    break;
  default:
    break;
  }
}

// Best-effort scalar typing for foreign XML text (no "t" hint).
PhArchive xmlScalar(const std::string &text) {
  if (text == "true")
    return PhArchive(true);
  if (text == "false")
    return PhArchive(false);
  try {
    size_t pos = 0;
    int64_t i = std::stoll(text, &pos);
    if (pos == text.size())
      return PhArchive(i);
  } catch (...) {
  }
  if (!text.empty() && text[0] != '-')
    try {
      size_t pos = 0;
      const uint64_t u = std::stoull(text, &pos);
      if (pos == text.size())
        return PhArchive(u);
    } catch (...) {
    }
  try {
    size_t pos = 0;
    double d = std::stod(text, &pos);
    if (pos == text.size())
      return PhArchive(d);
  } catch (...) {
  }
  return PhArchive(text);
}

PhArchive fromXml(const pugi::xml_node &elem) {
  std::string t = elem.attribute("t").as_string();
  if (t == "bool")
    return PhArchive(elem.text().as_bool());
  if (t == "int") {
    const std::string text = elem.text().as_string();
    if (!text.empty() && text[0] != '-' &&
        elem.text().as_ullong() >
            static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
      return PhArchive(static_cast<uint64_t>(elem.text().as_ullong()));
    return PhArchive(static_cast<int64_t>(elem.text().as_llong()));
  }
  if (t == "double")
    return PhArchive(elem.text().as_double());
  if (t == "str")
    return PhArchive(std::string(elem.text().as_string()));
  if (t == "arr") {
    PhArchive a = PhArchive::array();
    for (pugi::xml_node c = elem.first_child(); c; c = c.next_sibling())
      if (c.type() == pugi::node_element)
        a.push(fromXml(c));
    return a;
  }
  if (t == "obj") {
    PhArchive a = PhArchive::object();
    for (pugi::xml_node c = elem.first_child(); c; c = c.next_sibling())
      if (c.type() == pugi::node_element)
        a[c.name()] = fromXml(c);
    return a;
  }
  if (t == "null")
    return PhArchive{};

  // Foreign XML: infer object from element children, else scalar text.
  bool hasElementChild = false;
  for (pugi::xml_node c = elem.first_child(); c; c = c.next_sibling())
    if (c.type() == pugi::node_element) {
      hasElementChild = true;
      break;
    }
  if (hasElementChild) {
    PhArchive a = PhArchive::object();
    for (pugi::xml_node c = elem.first_child(); c; c = c.next_sibling())
      if (c.type() == pugi::node_element)
        a[c.name()] = fromXml(c);
    return a;
  }
  return xmlScalar(elem.text().as_string());
}

} // namespace

std::string PhArchive::dump(Format format) const {
  switch (format) {
  case Format::JSON:
    return dumpJson(*this, 2);
  case Format::YAML: {
    YAML::Emitter out;
    emitYaml(out, *this);
    return out.c_str();
  }
  case Format::XML: {
    pugi::xml_document doc;
    toXml(doc.append_child("archive"), *this);
    std::ostringstream oss;
    doc.save(oss, "  ");
    return oss.str();
  }
  case Format::TOML:
  default: {
    std::ostringstream oss;
    oss << toTomlTable(*this);
    return oss.str();
  }
  }
}

PhArchive PhArchive::parse(const std::string &text, Format format, bool *ok,
                           std::string *error) {
  if (ok)
    *ok = false;
  if (error)
    error->clear();
  const auto fail = [error](std::string why) {
    if (error)
      *error = std::move(why);
    return PhArchive{};
  };
  try {
    PhArchive result;
    switch (format) {
    case Format::JSON:
      if (isTooDeep(text))
        return fail(kTooDeep);
      // Throws on bad input; the message is what the catch below reports.
      result = fromNlohmann(Json::parse(text));
      break;
    case Format::YAML:
      result = fromYaml(YAML::Load(text));
      break;
    case Format::XML: {
      pugi::xml_document doc;
      const pugi::xml_parse_result parsed = doc.load_string(text.c_str());
      if (!parsed)
        return fail(std::string(parsed.description()) + " at offset " +
                    std::to_string(parsed.offset));
      result = fromXml(doc.document_element());
      break;
    }
    case Format::TOML:
    default:
      result = fromToml(toml::parse(text));
      break;
    }
    if (ok)
      *ok = true;
    return result;
  } catch (const toml::parse_error &e) {
    const auto &at = e.source().begin;
    return fail(std::string(e.description()) + " (line " +
                std::to_string(at.line) + ", column " +
                std::to_string(at.column) + ")");
  } catch (const std::exception &e) {
    return fail(e.what());
  } catch (...) {
    return fail("unreadable");
  }
}

std::string PhArchive::toJson(int indent) const {
  return dumpJson(*this, indent);
}

PhArchive PhArchive::fromJson(std::string_view text, bool *ok) {
  const Json parsed =
      isTooDeep(text) ? Json(Json::value_t::discarded)
                      : Json::parse(text.begin(), text.end(), nullptr, false);
  const bool parsedOk = !parsed.is_discarded();
  if (ok)
    *ok = parsedOk;
  return parsedOk ? fromNlohmann(parsed) : PhArchive{};
}

PhVariant PhArchive::toVariant() const {
  switch (type()) {
  case Type::Bool:
    return PhVariant(asBool());
  case Type::Int:
    if (const auto *big = std::get_if<uint64_t>(&_value))
      return PhVariant(*big);
    return PhVariant(asInt());
  case Type::Double:
    return PhVariant(asDouble());
  case Type::String:
    return PhVariant(asString());
  case Type::Array: {
    auto values = std::make_shared<std::vector<PhVariant>>();
    values->reserve(size());
    for (const auto &e : elements())
      values->push_back(e.toVariant());
    return PhVariant(std::move(values));
  }
  case Type::Object: {
    auto values = std::make_shared<std::map<std::string, PhVariant>>();
    for (const auto &[k, v] : members())
      (*values)[k] = v.toVariant();
    return PhVariant(std::move(values));
  }
  default:
    return PhVariant(nullptr);
  }
}

PhArchive PhArchive::fromVariant(const PhVariant &value) {
  return archiveOf(value, 0);
}

PhArchive::Format PhArchive::inferFormat(const std::string &path) {
  if (path.ends_with(".json"))
    return Format::JSON;
  if (path.ends_with(".yaml") || path.ends_with(".yml"))
    return Format::YAML;
  if (path.ends_with(".xml"))
    return Format::XML;
  return Format::TOML;
}
