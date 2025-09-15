#pragma once

#include <compare>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>

class PhObject;

/// Concept for types directly storable in PhProperty's variant.
template <typename T>
concept PhPropertyType =
    std::is_same_v<T, bool> || std::is_same_v<T, int> ||
    std::is_same_v<T, int64_t> || std::is_same_v<T, float> ||
    std::is_same_v<T, double> || std::is_same_v<T, std::string> ||
    std::is_same_v<T, std::shared_ptr<PhObject>> ||
    std::is_same_v<T, std::weak_ptr<PhObject>>;

/// A class for holding a variant of property types with type-safe operations.
class PhProperty {
public:
  using Value =
      std::variant<bool, int, int64_t, float, double, std::string,
                   std::shared_ptr<PhObject>, std::weak_ptr<PhObject>>;

  enum class ValueType : uint8_t {
    BOOL,
    INT,
    INT64,
    FLOAT,
    DOUBLE,
    STRING,
    OBJECT_SHARED,
    OBJECT_WEAK,
    INVALID
  };

private:
  Value _value;
  mutable bool _isDirty = false;

public:
  // Constructors
  PhProperty();

  template <typename T>
    requires(PhPropertyType<std::decay_t<T>> ||
             std::is_same_v<std::decay_t<T>, const char *>)
  PhProperty(T &&value);

  // Assignment
  template <typename T>
    requires(PhPropertyType<std::decay_t<T>> ||
             std::is_same_v<std::decay_t<T>, const char *>)
  PhProperty &operator=(T &&value);

  // Value Access
  template <typename T>
    requires(PhPropertyType<std::decay_t<T>> ||
             std::is_same_v<std::decay_t<T>, const char *>)
  void setValue(T &&value);

  template <typename T> T getValue() const;

  // Named Conversion Functions
  bool toBool() const;
  int toInt() const;
  int64_t toInt64() const;
  float toFloat() const;
  double toDouble() const;
  std::string toString() const;
  std::shared_ptr<PhObject> toSharedPtr() const;

  // Explicit Conversion
  explicit operator bool() const;
  explicit operator int() const;
  explicit operator int64_t() const;
  explicit operator float() const;
  explicit operator double() const;
  explicit operator std::string() const;
  explicit operator std::shared_ptr<PhObject>() const;

  // Comparison
  template <typename T> bool operator==(const T &other) const;

  // Type Checking
  template <PhPropertyType T> constexpr bool is() const noexcept;
  constexpr bool isBool() const noexcept;
  constexpr bool isInt() const noexcept;
  constexpr bool isInt64() const noexcept;
  constexpr bool isFloat() const noexcept;
  constexpr bool isDouble() const noexcept;
  constexpr bool isString() const noexcept;
  constexpr bool isObjectRef() const noexcept;
  constexpr bool isNumeric() const noexcept;

  // Object Reference Access
  std::shared_ptr<PhObject> getObjectRef() const;
  std::weak_ptr<PhObject> getWeakRef() const;

  // Dirty Flag Management
  constexpr bool isDirty() const noexcept;
  void clearDirty() noexcept;
  void markDirty() noexcept;

  // Utilities
  constexpr ValueType getValueType() const;

  // Compound Assignment & Increment/Decrement
  PhProperty &operator+=(const PhProperty &other);
  PhProperty &operator-=(const PhProperty &other);
  PhProperty &operator*=(const PhProperty &other);
  PhProperty &operator/=(const PhProperty &other);
  PhProperty &operator++();
  PhProperty operator++(int);
  PhProperty &operator--();
  PhProperty operator--(int);

  // Friend Declarations
  friend PhProperty operator+(const PhProperty &lhs, const PhProperty &rhs);
  friend PhProperty operator-(const PhProperty &lhs, const PhProperty &rhs);
  friend PhProperty operator*(const PhProperty &lhs, const PhProperty &rhs);
  friend PhProperty operator/(const PhProperty &lhs, const PhProperty &rhs);
  friend auto operator<=>(const PhProperty &lhs, const PhProperty &rhs);
};

//==============================================================================
// MEMBER FUNCTION IMPLEMENTATIONS
//==============================================================================

inline PhProperty::PhProperty() : _value(0) {}

template <typename T>
  requires(PhPropertyType<std::decay_t<T>> ||
           std::is_same_v<std::decay_t<T>, const char *>)
inline PhProperty::PhProperty(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, const char *>) {
    _value = std::string(value);
  } else {
    _value = std::forward<T>(value);
  }
}

template <typename T>
  requires(PhPropertyType<std::decay_t<T>> ||
           std::is_same_v<std::decay_t<T>, const char *>)
inline PhProperty &PhProperty::operator=(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, const char *>) {
    _value = std::string(value);
  } else {
    _value = std::forward<T>(value);
  }
  markDirty();
  return *this;
}

template <typename T>
  requires(PhPropertyType<std::decay_t<T>> ||
           std::is_same_v<std::decay_t<T>, const char *>)
inline void PhProperty::setValue(T &&value) {
  *this = std::forward<T>(value);
}

template <typename T> inline T PhProperty::getValue() const {
  T result{};
  std::visit(
      [&result](auto &&arg) {
        using ArgType = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, ArgType>) {
          result = arg;
        } else if constexpr (std::is_arithmetic_v<T> &&
                             std::is_arithmetic_v<ArgType>) {
          result = static_cast<T>(arg);
        } else {
          throw std::bad_variant_access();
        }
      },
      _value);
  return result;
}

inline PhProperty::operator bool() const { return getValue<bool>(); }
inline PhProperty::operator int() const { return getValue<int>(); }
inline PhProperty::operator int64_t() const { return getValue<int64_t>(); }
inline PhProperty::operator float() const { return getValue<float>(); }
inline PhProperty::operator double() const { return getValue<double>(); }
inline PhProperty::operator std::string() const {
  return getValue<std::string>();
}
inline PhProperty::operator std::shared_ptr<PhObject>() const {
  return getObjectRef();
}

inline bool PhProperty::toBool() const { return getValue<bool>(); }
inline int PhProperty::toInt() const { return getValue<int>(); }
inline int64_t PhProperty::toInt64() const { return getValue<int64_t>(); }
inline float PhProperty::toFloat() const { return getValue<float>(); }
inline double PhProperty::toDouble() const { return getValue<double>(); }
inline std::shared_ptr<PhObject> PhProperty::toSharedPtr() const {
  if (is<std::shared_ptr<PhObject>>())
    return std::get<std::shared_ptr<PhObject>>(_value);
  if (is<std::weak_ptr<PhObject>>())
    return std::get<std::weak_ptr<PhObject>>(_value).lock();
  return nullptr;
}

/// Provides a direct comparison path to avoid implicit conversion ambiguity.
template <typename T> inline bool PhProperty::operator==(const T &other) const {
  try {
    return getValue<T>() == other;
  } catch (const std::bad_variant_access &) {
    return false;
  }
}

template <PhPropertyType T> constexpr bool PhProperty::is() const noexcept {
  return std::holds_alternative<T>(_value);
}

constexpr bool PhProperty::isBool() const noexcept { return is<bool>(); }
constexpr bool PhProperty::isInt() const noexcept { return is<int>(); }
constexpr bool PhProperty::isInt64() const noexcept { return is<int64_t>(); }
constexpr bool PhProperty::isFloat() const noexcept { return is<float>(); }
constexpr bool PhProperty::isDouble() const noexcept { return is<double>(); }
constexpr bool PhProperty::isString() const noexcept {
  return is<std::string>();
}

constexpr bool PhProperty::isObjectRef() const noexcept {
  return is<std::shared_ptr<PhObject>>() || is<std::weak_ptr<PhObject>>();
}

constexpr bool PhProperty::isNumeric() const noexcept {
  return is<int>() || is<int64_t>() || is<float>() || is<double>();
}

inline std::shared_ptr<PhObject> PhProperty::getObjectRef() const {
  if (is<std::shared_ptr<PhObject>>())
    return std::get<std::shared_ptr<PhObject>>(_value);
  if (is<std::weak_ptr<PhObject>>())
    return std::get<std::weak_ptr<PhObject>>(_value).lock();
  return nullptr;
}

inline std::weak_ptr<PhObject> PhProperty::getWeakRef() const {
  if (is<std::shared_ptr<PhObject>>())
    return std::get<std::shared_ptr<PhObject>>(_value);
  if (is<std::weak_ptr<PhObject>>())
    return std::get<std::weak_ptr<PhObject>>(_value);
  return {};
}

constexpr bool PhProperty::isDirty() const noexcept { return _isDirty; }
inline void PhProperty::clearDirty() noexcept { _isDirty = false; }
inline void PhProperty::markDirty() noexcept { _isDirty = true; }

constexpr PhProperty::ValueType PhProperty::getValueType() const {
  if (is<bool>())
    return ValueType::BOOL;
  if (is<int>())
    return ValueType::INT;
  if (is<int64_t>())
    return ValueType::INT64;
  if (is<float>())
    return ValueType::FLOAT;
  if (is<double>())
    return ValueType::DOUBLE;
  if (is<std::string>())
    return ValueType::STRING;
  if (is<std::shared_ptr<PhObject>>())
    return ValueType::OBJECT_SHARED;
  if (is<std::weak_ptr<PhObject>>())
    return ValueType::OBJECT_WEAK;
  return ValueType::INVALID;
}

inline PhProperty &PhProperty::operator+=(const PhProperty &other) {
  return *this = *this + other;
}
inline PhProperty &PhProperty::operator-=(const PhProperty &other) {
  return *this = *this - other;
}
inline PhProperty &PhProperty::operator*=(const PhProperty &other) {
  return *this = *this * other;
}
inline PhProperty &PhProperty::operator/=(const PhProperty &other) {
  return *this = *this / other;
}
inline PhProperty &PhProperty::operator++() { return *this += 1; }
inline PhProperty PhProperty::operator++(int) {
  PhProperty temp = *this;
  ++(*this);
  return temp;
}
inline PhProperty &PhProperty::operator--() { return *this -= 1; }
inline PhProperty PhProperty::operator--(int) {
  PhProperty temp = *this;
  --(*this);
  return temp;
}

//==============================================================================
// FREE FUNCTION IMPLEMENTATIONS
//==============================================================================

inline auto operator<=>(const PhProperty &lhs, const PhProperty &rhs) {
  return std::visit(
      [](auto &&a, auto &&b) -> std::partial_ordering {
        using T1 = std::decay_t<decltype(a)>;
        using T2 = std::decay_t<decltype(b)>;

        if constexpr (std::is_arithmetic_v<T1> && std::is_arithmetic_v<T2>) {
          double val1 = static_cast<double>(a);
          double val2 = static_cast<double>(b);
          return val1 <=> val2;
        } else if constexpr (std::is_same_v<T1, T2>) {
          if constexpr (requires { a <=> b; }) {
            return a <=> b;
          }
        }
        return std::partial_ordering::unordered;
      },
      lhs._value, rhs._value);
}

inline bool operator==(const PhProperty &lhs, const PhProperty &rhs) {
  return (lhs <=> rhs) == 0;
}

inline PhProperty operator+(const PhProperty &lhs, const PhProperty &rhs) {
  return std::visit(
      [&](auto &&a, auto &&b) -> PhProperty {
        if constexpr (std::is_same_v<std::decay_t<decltype(a)>, std::string> ||
                      std::is_same_v<std::decay_t<decltype(b)>, std::string>) {
          return PhProperty(lhs.toString() + rhs.toString());
        } else if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                             std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhProperty(static_cast<double>(a) + static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for addition");
      },
      lhs._value, rhs._value);
}

inline PhProperty operator-(const PhProperty &lhs, const PhProperty &rhs) {
  return std::visit(
      [](auto &&a, auto &&b) -> PhProperty {
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhProperty(static_cast<double>(a) - static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for subtraction");
      },
      lhs._value, rhs._value);
}

inline PhProperty operator*(const PhProperty &lhs, const PhProperty &rhs) {
  return std::visit(
      [](auto &&a, auto &&b) -> PhProperty {
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhProperty(static_cast<double>(a) * static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for multiplication");
      },
      lhs._value, rhs._value);
}

inline PhProperty operator/(const PhProperty &lhs, const PhProperty &rhs) {
  return std::visit(
      [](auto &&a, auto &&b) -> PhProperty {
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          if (static_cast<double>(b) == 0.0)
            throw std::runtime_error("Division by zero");
          return PhProperty(static_cast<double>(a) / static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for division");
      },
      lhs._value, rhs._value);
}

inline std::ostream &operator<<(std::ostream &os, const PhProperty &prop) {
  os << prop.toString();
  return os;
}

#define PH_PROPERTY(type, name, defaultValue)                                  \
private:                                                                       \
  PhProperty _##name{defaultValue};                                            \
                                                                               \
public:                                                                        \
  type get##name() const { return _##name.getValue<type>(); }                  \
  void set##name(type value) { _##name = value; }                              \
                                                                               \
private:                                                                       \
  struct Initializer_##name {                                                  \
    Initializer_##name(PhObject *obj, PhProperty *prop_ptr) {                  \
      obj->addProperty(#name, prop_ptr);                                       \
    }                                                                          \
  };                                                                           \
  Initializer_##name _initializer_##name = Initializer_##name(this, &_##name);
