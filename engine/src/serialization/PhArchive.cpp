#include "serialization/PhArchive.hpp"

#include <sstream>

#include <nlohmann/json.hpp>
#include <pugixml.hpp>
#include <toml++/toml.hpp>
#include <yaml-cpp/yaml.h>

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
  default:
    return Type::Null;
  }
}

bool PhArchive::asBool(bool def) const {
  if (auto *v = std::get_if<bool>(&_value))
    return *v;
  if (auto *v = std::get_if<int64_t>(&_value))
    return *v != 0;
  return def;
}

int64_t PhArchive::asInt(int64_t def) const {
  if (auto *v = std::get_if<int64_t>(&_value))
    return *v;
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

std::vector<PhArchive::Member> &PhArchive::members() {
  if (!std::holds_alternative<std::vector<Member>>(_value))
    _value = std::vector<Member>{};
  return std::get<std::vector<Member>>(_value);
}

const std::vector<PhArchive::Member> &PhArchive::members() const {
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

std::vector<PhArchive> &PhArchive::elements() {
  if (!std::holds_alternative<std::vector<PhArchive>>(_value))
    _value = std::vector<PhArchive>{};
  return std::get<std::vector<PhArchive>>(_value);
}

const std::vector<PhArchive> &PhArchive::elements() const {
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
nlohmann::json toJson(const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    return a.asBool();
  case PhArchive::Type::Int:
    return a.asInt();
  case PhArchive::Type::Double:
    return a.asDouble();
  case PhArchive::Type::String:
    return a.asString();
  case PhArchive::Type::Array: {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &e : a.elements())
      arr.push_back(toJson(e));
    return arr;
  }
  case PhArchive::Type::Object: {
    nlohmann::json obj = nlohmann::json::object();
    for (const auto &[k, v] : a.members())
      obj[k] = toJson(v);
    return obj;
  }
  default:
    return nullptr;
  }
}

PhArchive fromJson(const nlohmann::json &j) {
  if (j.is_boolean())
    return PhArchive(j.get<bool>());
  if (j.is_number_integer() || j.is_number_unsigned())
    return PhArchive(j.get<int64_t>());
  if (j.is_number_float())
    return PhArchive(j.get<double>());
  if (j.is_string())
    return PhArchive(j.get<std::string>());
  if (j.is_array()) {
    PhArchive a = PhArchive::array();
    for (const auto &e : j)
      a.push(fromJson(e));
    return a;
  }
  if (j.is_object()) {
    PhArchive a = PhArchive::object();
    for (auto it = j.begin(); it != j.end(); ++it)
      a[it.key()] = fromJson(it.value());
    return a;
  }
  return PhArchive{};
}

// ---- YAML ----
YAML::Node toYaml(const PhArchive &a) {
  switch (a.type()) {
  case PhArchive::Type::Bool:
    return YAML::Node(a.asBool());
  case PhArchive::Type::Int:
    return YAML::Node(a.asInt());
  case PhArchive::Type::Double:
    return YAML::Node(a.asDouble());
  case PhArchive::Type::String:
    return YAML::Node(a.asString());
  case PhArchive::Type::Array: {
    YAML::Node n(YAML::NodeType::Sequence);
    for (const auto &e : a.elements())
      n.push_back(toYaml(e));
    return n;
  }
  case PhArchive::Type::Object: {
    YAML::Node n(YAML::NodeType::Map);
    for (const auto &[k, v] : a.members())
      n[k] = toYaml(v);
    return n;
  }
  default:
    return YAML::Node();
  }
}

PhArchive fromYaml(const YAML::Node &n) {
  switch (n.Type()) {
  case YAML::NodeType::Scalar: {
    try {
      return PhArchive(n.as<bool>());
    } catch (...) {
    }
    try {
      return PhArchive(n.as<int64_t>());
    } catch (...) {
    }
    try {
      return PhArchive(n.as<double>());
    } catch (...) {
    }
    return PhArchive(n.as<std::string>());
  }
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
  if (t == "int")
    return PhArchive(static_cast<int64_t>(elem.text().as_llong()));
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
    return toJson(*this).dump(2);
  case Format::YAML:
    return YAML::Dump(toYaml(*this));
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

PhArchive PhArchive::parse(const std::string &text, Format format, bool *ok) {
  if (ok)
    *ok = false;
  try {
    PhArchive result;
    switch (format) {
    case Format::JSON:
      result = fromJson(nlohmann::json::parse(text));
      break;
    case Format::YAML:
      result = fromYaml(YAML::Load(text));
      break;
    case Format::XML: {
      pugi::xml_document doc;
      if (!doc.load_string(text.c_str()))
        return PhArchive{};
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
  } catch (...) {
    return PhArchive{};
  }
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
