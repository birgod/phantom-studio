#pragma once

#include "reflection/PhApi.hpp"

#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

class PhVariant;

// Format-neutral document tree. Reflection and scene graphs serialize into a
// PhArchive; the concrete on-disk format (TOML/JSON/YAML/XML) is selected only
// at dump()/parse() time. This is the single intermediate representation: each
// format implements one read and one write conversion, nothing more.
//
// It is also the engine's JSON value. What crosses the engine's API as JSON --
// a tool's arguments, a provider's message, a request body -- is one of these,
// so code outside the engine needs no JSON library of its own to speak it.
// toJson() and fromJson() are the JSON shorthands. Objects keep their members
// in the order they were written or parsed, and a lookup walks them: these are
// documents of tens of members, not tables of thousands.
class PH_API PhArchive {
public:
  enum class Type { Null, Bool, Int, Double, String, Array, Object };
  enum class Format { TOML, JSON, YAML, XML };

  using Member = std::pair<std::string, PhArchive>;

  PhArchive() = default;
  PhArchive(std::nullptr_t) {}
  PhArchive(bool value) : _value(value) {}
  // Every integer is an Int. One past INT64_MAX, which JSON can carry and a
  // uint64 member of a DDS or ROS message can hold, keeps every digit: as<
  // uint64_t>() reads it back exactly, asInt() reads INT64_MAX.
  template <std::integral T>
    requires(!std::same_as<T, bool>)
  PhArchive(T value) {
    if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t)) {
      if (value > static_cast<T>(std::numeric_limits<int64_t>::max())) {
        _value = static_cast<uint64_t>(value);
        return;
      }
    }
    _value = static_cast<int64_t>(value);
  }
  PhArchive(double value) : _value(value) {}
  PhArchive(std::string value) : _value(std::move(value)) {}
  PhArchive(std::string_view value) : _value(std::string(value)) {}
  PhArchive(const char *value) : _value(std::string(value)) {}
  // Braces are not an object: say object(). Without this, {{"key", "value"}}
  // would build a std::string from two unrelated pointers.
  PhArchive(std::initializer_list<Member>) = delete;

  static PhArchive object();
  static PhArchive array();
  // A whole document in one expression:
  //   PhArchive::object({{"type", "object"},
  //                      {"required", PhArchive::array({"path"})}})
  // Object and array are always said, never guessed from the braces' shape.
  static PhArchive object(std::initializer_list<Member> members);
  static PhArchive array(std::initializer_list<PhArchive> elements);
  // An array of a range's elements, each made a PhArchive as above
  // (std::vector<std::string>, a tensor's shape, ...).
  template <std::ranges::input_range R>
  static PhArchive arrayOf(const R &range);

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

  // The same, by type: bool, any integer, float, double or std::string. def
  // when this node holds nothing T is read from (as the asX above decide).
  // As a PhArchive it is a copy of the node, whatever it holds.
  template <typename T> T as(T def = T{}) const;
  // Member `key` as T. def when there is no such member, when it is null, or
  // when it holds nothing T is read from. Never throws, never inserts.
  // value(key, PhArchive::object()) is the member, or an empty object.
  template <typename T> T value(const std::string &key, T def) const;
  std::string value(const std::string &key, const char *def) const {
    return value<std::string>(key, def);
  }

  // Object access. operator[] turns this node into an object on first write
  // and returns a mutable reference to the (possibly new) member. On a const
  // node it only reads: the member, or a null node when there is none, so a
  // path reads through in one expression (message["usage"]["input_tokens"]).
  PhArchive &operator[](const std::string &key);
  const PhArchive &operator[](const std::string &key) const;
  const PhArchive *find(const std::string &key) const;
  bool has(const std::string &key) const;
  void remove(const std::string &key);
  // Not on a temporary: `for (x : f().members())` would read a node already
  // destroyed. Keep the node in a variable first.
  std::vector<Member> &members() &;
  const std::vector<Member> &members() const &;
  void members() const && = delete;

  // Array access. push() turns this node into an array on first write, and so
  // does indexing a mutable node, which fills up to the index with nulls. On a
  // const node an index past the end reads as null.
  void push(PhArchive node);
  PhArchive &operator[](size_t index);
  const PhArchive &operator[](size_t index) const;
  std::vector<PhArchive> &elements() &;
  const std::vector<PhArchive> &elements() const &;
  void elements() const && = delete; // as members()
  // Members of an object, elements of an array; 0 for a scalar.
  size_t size() const;
  bool empty() const { return size() == 0; }

  // Serialization. ok (if provided) reports parse success; error (if
  // provided) says what is wrong with text that does not parse, and where,
  // for a person to read (empty when it parses).
  std::string dump(Format format) const;
  static PhArchive parse(const std::string &text, Format format,
                         bool *ok = nullptr, std::string *error = nullptr);
  static Format inferFormat(const std::string &path);

  // JSON text: on one line when indent is negative (what goes over a wire),
  // pretty-printed with that many spaces otherwise. Text that is not UTF-8 is
  // written with U+FFFD in place of the bad bytes rather than refused.
  std::string toJson(int indent = -1) const;
  // Null on malformed text, with ok (if provided) false; and so on text that is
  // nested more than 512 deep, which nobody writes but to use up the stack.
  static PhArchive fromJson(std::string_view text, bool *ok = nullptr);

  // Untyped bridge to reflection values. Null, bool, integer, real and string
  // map to themselves (null to a null PhVariant); an array to a
  // std::vector<PhVariant>, an object to a std::map<std::string, PhVariant>,
  // which orders the keys.
  PhVariant toVariant() const;
  // The reverse. Any reflected container is read as well: a sequence or a set
  // as an array, an associative one as an object keyed by its keys' text.
  // Anything else -- an object reference, an image -- is null: what that is
  // in a document is for the caller to say.
  static PhArchive fromVariant(const PhVariant &value);

  // Same tree: same types and values, objects in the same member order.
  bool operator==(const PhArchive &) const = default;

private:
  // The uint64_t is an Int past INT64_MAX, and only that: a smaller one is
  // always the int64_t, so one value has one representation and == holds.
  using Value =
      std::variant<std::monostate, bool, int64_t, double, std::string,
                   std::vector<PhArchive>, std::vector<Member>, uint64_t>;
  Value _value;
};

template <typename T> T PhArchive::as(T def) const {
  if constexpr (std::is_same_v<T, bool>) {
    return asBool(def);
  } else if constexpr (std::is_integral_v<T>) {
    // Past INT64_MAX: an integer kept whole (see above), or a real that large.
    if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t)) {
      if (const uint64_t *u = std::get_if<uint64_t>(&_value))
        return static_cast<T>(*u);
      if (const double *d = std::get_if<double>(&_value);
          d && *d >= 9223372036854775808.0) // 2^63
        return *d >= 18446744073709551616.0 // 2^64
                   ? std::numeric_limits<T>::max()
                   : static_cast<T>(*d);
    }
    return static_cast<T>(asInt(static_cast<int64_t>(def)));
  } else if constexpr (std::is_floating_point_v<T>) {
    return static_cast<T>(asDouble(static_cast<double>(def)));
  } else if constexpr (std::is_same_v<T, PhArchive>) {
    return *this; // any node is one
  } else {
    static_assert(std::is_same_v<T, std::string>,
                  "PhArchive::as reads bool, integers, floating point and "
                  "std::string");
    return asString(std::move(def));
  }
}

template <std::ranges::input_range R>
PhArchive PhArchive::arrayOf(const R &range) {
  PhArchive a = array();
  for (const auto &item : range)
    a.push(PhArchive(item));
  return a;
}

template <typename T> T PhArchive::value(const std::string &key, T def) const {
  const PhArchive *member = find(key);
  if (!member || member->isNull())
    return def;
  return member->as<T>(std::move(def));
}
