#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

// Format-neutral document tree. Reflection and scene graphs serialize into a
// PhArchive; the concrete on-disk format (TOML/JSON/YAML/XML) is selected only
// at dump()/parse() time. This is the single intermediate representation: each
// format implements one read and one write conversion, nothing more.
class PH_API PhArchive {
public:
  enum class Type { Null, Bool, Int, Double, String, Array, Object };
  enum class Format { TOML, JSON, YAML, XML };

  using Member = std::pair<std::string, PhArchive>;

  PhArchive() = default;
  PhArchive(bool value) : _value(value) {}
  PhArchive(int64_t value) : _value(value) {}
  PhArchive(double value) : _value(value) {}
  PhArchive(std::string value) : _value(std::move(value)) {}
  PhArchive(const char *value) : _value(std::string(value)) {}

  static PhArchive object();
  static PhArchive array();

  Type type() const;
  bool isNull() const { return type() == Type::Null; }
  bool isBool() const { return type() == Type::Bool; }
  bool isInt() const { return type() == Type::Int; }
  bool isDouble() const { return type() == Type::Double; }
  bool isNumber() const { return isInt() || isDouble(); }
  bool isString() const { return type() == Type::String; }
  bool isArray() const { return type() == Type::Array; }
  bool isObject() const { return type() == Type::Object; }

  // Scalar access (with defaults for safe reads).
  bool asBool(bool def = false) const;
  int64_t asInt(int64_t def = 0) const;
  double asDouble(double def = 0.0) const;
  std::string asString(std::string def = {}) const;

  // Object access. operator[] turns this node into an object on first write
  // and returns a mutable reference to the (possibly new) member.
  PhArchive &operator[](const std::string &key);
  const PhArchive *find(const std::string &key) const;
  bool has(const std::string &key) const;
  void remove(const std::string &key);
  std::vector<Member> &members();
  const std::vector<Member> &members() const;

  // Array access. push() turns this node into an array on first write.
  void push(PhArchive node);
  std::vector<PhArchive> &elements();
  const std::vector<PhArchive> &elements() const;
  size_t size() const;

  // Serialization. ok (if provided) reports parse success.
  std::string dump(Format format) const;
  static PhArchive parse(const std::string &text, Format format,
                         bool *ok = nullptr);
  static Format inferFormat(const std::string &path);

  // Same tree: same types and values, objects in the same member order.
  bool operator==(const PhArchive &) const = default;

private:
  using Value = std::variant<std::monostate, bool, int64_t, double, std::string,
                             std::vector<PhArchive>, std::vector<Member>>;
  Value _value;
};
