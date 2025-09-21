#pragma once

#include "PhApi.hpp"
#include <compare>
#include <concepts>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>

class PhClass;

// Concept for PhClass derivatives
template <typename T>
concept PhClassDerived = std::derived_from<T, PhClass>;

// Concept for types directly storable in PhVariant's variant
template <typename T>
concept PhVariantType =
    std::is_same_v<T, bool> || std::is_same_v<T, int> ||
    std::is_same_v<T, int64_t> || std::is_same_v<T, float> ||
    std::is_same_v<T, double> || std::is_same_v<T, std::string> ||
    std::is_same_v<T, std::shared_ptr<PhClass>> ||
    std::is_same_v<T, std::weak_ptr<PhClass>>;

/// A class for holding a variant of property types with type-safe operations
class PH_API PhVariant {
public:
  // Use std::monostate to represent an invalid state
  using Value = std::variant<std::monostate, bool, int, int64_t, float, double,
                             std::string, std::shared_ptr<PhClass>,
                             std::weak_ptr<PhClass>>;

  enum class ValueType : uint8_t {
    INVALID,
    BOOL,
    INT,
    INT64,
    FLOAT,
    DOUBLE,
    STRING,
    OBJECT_SHARED,
    OBJECT_WEAK,
  };

private:
  Value _value;
  mutable bool _isDirty = false;

public:
  //
  // Constructors & Assignment
  //
  PhVariant();
  PhVariant(std::nullptr_t);

  // Basic types
  template <typename T>
    requires(PhVariantType<std::decay_t<T>> ||
             std::is_same_v<std::decay_t<T>, const char *>)
  PhVariant(T &&value);

  template <typename T>
    requires(PhVariantType<std::decay_t<T>> ||
             std::is_same_v<std::decay_t<T>, const char *>)
  PhVariant &operator=(T &&value);

  // PhClass derived smart pointers
  template <PhClassDerived T> PhVariant(std::shared_ptr<T> value);
  template <PhClassDerived T> PhVariant(std::weak_ptr<T> value);
  template <PhClassDerived T> PhVariant &operator=(std::shared_ptr<T> value);
  template <PhClassDerived T> PhVariant &operator=(std::weak_ptr<T> value);

  PhVariant &operator=(std::nullptr_t);

  //
  // Value Access & Conversion
  //
  template <typename T> void setValue(T &&value);
  template <PhClassDerived T> void setValue(std::shared_ptr<T> value);
  template <PhClassDerived T> void setValue(std::weak_ptr<T> value);

  template <typename T> T getValue() const;
  template <PhClassDerived T> std::shared_ptr<T> getAs() const;
  template <PhClassDerived T> std::weak_ptr<T> getWeakAs() const;

  bool toBool() const;
  int toInt() const;
  int64_t toInt64() const;
  float toFloat() const;
  double toDouble() const;
  std::string toString() const;
  std::shared_ptr<PhClass> toSharedPtr() const;

  explicit operator bool() const;
  explicit operator int() const;
  explicit operator int64_t() const;
  explicit operator float() const;
  explicit operator double() const;
  explicit operator std::string() const;
  explicit operator std::shared_ptr<PhClass>() const;

  //
  // Type Checking & State
  //
  constexpr bool isValid() const noexcept;
  template <PhVariantType T> constexpr bool is() const noexcept;
  constexpr bool isBool() const noexcept;
  constexpr bool isInt() const noexcept;
  constexpr bool isInt64() const noexcept;
  constexpr bool isFloat() const noexcept;
  constexpr bool isDouble() const noexcept;
  constexpr bool isString() const noexcept;
  constexpr bool isObjectRef() const noexcept;
  constexpr bool isNumeric() const noexcept;
  template <PhClassDerived T> bool holdsType() const;

  std::shared_ptr<PhClass> getObjectRef() const;
  std::weak_ptr<PhClass> getWeakRef() const;

  constexpr bool isDirty() const noexcept;
  void clearDirty() noexcept;
  void markDirty() noexcept;

  constexpr ValueType getValueType() const;

  //
  // Operators
  //
  template <typename T> bool operator==(const T &other) const;
  bool operator==(std::nullptr_t) const;

  PhVariant &operator+=(const PhVariant &other);
  PhVariant &operator-=(const PhVariant &other);
  PhVariant &operator*=(const PhVariant &other);
  PhVariant &operator/=(const PhVariant &other);
  PhVariant &operator++();
  PhVariant operator++(int);
  PhVariant &operator--();
  PhVariant operator--(int);

  friend PhVariant operator+(const PhVariant &lhs, const PhVariant &rhs);
  friend PhVariant operator-(const PhVariant &lhs, const PhVariant &rhs);
  friend PhVariant operator*(const PhVariant &lhs, const PhVariant &rhs);
  friend PhVariant operator/(const PhVariant &lhs, const PhVariant &rhs);
  friend auto operator<=>(const PhVariant &lhs, const PhVariant &rhs);
};

//==============================================================================
// MEMBER FUNCTION IMPLEMENTATIONS
//==============================================================================

inline PhVariant::PhVariant() : _value(std::monostate{}) {}

inline PhVariant::PhVariant(std::nullptr_t) : _value(std::monostate{}) {}

template <typename T>
  requires(PhVariantType<std::decay_t<T>> ||
           std::is_same_v<std::decay_t<T>, const char *>)
inline PhVariant::PhVariant(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, const char *>) {
    _value = std::string(value);
  } else {
    _value = std::forward<T>(value);
  }
}

template <PhClassDerived T>
inline PhVariant::PhVariant(std::shared_ptr<T> value)
    : _value(std::static_pointer_cast<PhClass>(value)) {}

template <PhClassDerived T>
inline PhVariant::PhVariant(std::weak_ptr<T> value)
    : _value(std::weak_ptr<PhClass>(value)) {}

template <typename T>
  requires(PhVariantType<std::decay_t<T>> ||
           std::is_same_v<std::decay_t<T>, const char *>)
inline PhVariant &PhVariant::operator=(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, const char *>) {
    _value = std::string(value);
  } else {
    _value = std::forward<T>(value);
  }
  markDirty();
  return *this;
}

template <PhClassDerived T>
inline PhVariant &PhVariant::operator=(std::shared_ptr<T> value) {
  _value = std::static_pointer_cast<PhClass>(value);
  markDirty();
  return *this;
}

template <PhClassDerived T>
inline PhVariant &PhVariant::operator=(std::weak_ptr<T> value) {
  _value = std::weak_ptr<PhClass>(value);
  markDirty();
  return *this;
}

inline PhVariant &PhVariant::operator=(std::nullptr_t) {
  _value = std::monostate{};
  markDirty();
  return *this;
}

template <typename T> inline void PhVariant::setValue(T &&value) {
  *this = std::forward<T>(value);
}

template <PhClassDerived T>
inline void PhVariant::setValue(std::shared_ptr<T> value) {
  *this = value;
}

template <PhClassDerived T>
inline void PhVariant::setValue(std::weak_ptr<T> value) {
  *this = value;
}

template <typename T> inline T PhVariant::getValue() const {
  if (!isValid()) {
    throw std::bad_variant_access();
  }

  if constexpr (std::is_constructible_v<T, decltype(std::get<T>(_value))>) {
    if (std::holds_alternative<T>(_value)) {
      return std::get<T>(_value);
    }
  }

  if constexpr (std::is_arithmetic_v<T>) {
    return std::visit(
        [](auto &&arg) -> T {
          using ArgType = std::decay_t<decltype(arg)>;
          if constexpr (std::is_arithmetic_v<ArgType>) {
            return static_cast<T>(arg);
          }
          throw std::bad_variant_access();
        },
        _value);
  }

  throw std::bad_variant_access();
}

template <PhClassDerived T> inline std::shared_ptr<T> PhVariant::getAs() const {
  if (auto base = getObjectRef()) {
    return std::dynamic_pointer_cast<T>(base);
  }
  return nullptr;
}

template <PhClassDerived T>
inline std::weak_ptr<T> PhVariant::getWeakAs() const {
  if (auto weak = getWeakRef(); !weak.expired()) {
    if (auto base = weak.lock()) {
      return std::dynamic_pointer_cast<T>(base);
    }
  }
  return {};
}

template <PhClassDerived T> inline bool PhVariant::holdsType() const {
  if (auto ptr = getObjectRef()) {
    return dynamic_cast<T *>(ptr.get()) != nullptr;
  }
  return false;
}

inline PhVariant::operator bool() const { return getValue<bool>(); }
inline PhVariant::operator int() const { return getValue<int>(); }
inline PhVariant::operator int64_t() const { return getValue<int64_t>(); }
inline PhVariant::operator float() const { return getValue<float>(); }
inline PhVariant::operator double() const { return getValue<double>(); }
inline PhVariant::operator std::string() const {
  return getValue<std::string>();
}
inline PhVariant::operator std::shared_ptr<PhClass>() const {
  return getObjectRef();
}

inline bool PhVariant::toBool() const { return getValue<bool>(); }
inline int PhVariant::toInt() const { return getValue<int>(); }
inline int64_t PhVariant::toInt64() const { return getValue<int64_t>(); }
inline float PhVariant::toFloat() const { return getValue<float>(); }
inline double PhVariant::toDouble() const { return getValue<double>(); }
inline std::shared_ptr<PhClass> PhVariant::toSharedPtr() const {
  if (is<std::shared_ptr<PhClass>>())
    return std::get<std::shared_ptr<PhClass>>(_value);
  if (is<std::weak_ptr<PhClass>>())
    return std::get<std::weak_ptr<PhClass>>(_value).lock();
  return nullptr;
}

template <typename T> inline bool PhVariant::operator==(const T &other) const {
  if (!isValid()) {
    return false;
  }
  return std::visit(
      [&other](auto &&arg) -> bool {
        using ArgType = std::decay_t<decltype(arg)>;
        if constexpr (std::is_arithmetic_v<T> &&
                      std::is_arithmetic_v<ArgType>) {
          return static_cast<double>(arg) == static_cast<double>(other);
        } else if constexpr (std::is_same_v<ArgType, T>) {
          return arg == other;
        }
        return false;
      },
      _value);
}

inline bool PhVariant::operator==(std::nullptr_t) const { return !isValid(); }

constexpr bool PhVariant::isValid() const noexcept {
  return !std::holds_alternative<std::monostate>(_value);
}

template <PhVariantType T> constexpr bool PhVariant::is() const noexcept {
  return std::holds_alternative<T>(_value);
}

constexpr bool PhVariant::isBool() const noexcept { return is<bool>(); }
constexpr bool PhVariant::isInt() const noexcept { return is<int>(); }
constexpr bool PhVariant::isInt64() const noexcept { return is<int64_t>(); }
constexpr bool PhVariant::isFloat() const noexcept { return is<float>(); }
constexpr bool PhVariant::isDouble() const noexcept { return is<double>(); }
constexpr bool PhVariant::isString() const noexcept {
  return is<std::string>();
}

constexpr bool PhVariant::isObjectRef() const noexcept {
  return is<std::shared_ptr<PhClass>>() || is<std::weak_ptr<PhClass>>();
}

constexpr bool PhVariant::isNumeric() const noexcept {
  return is<int>() || is<int64_t>() || is<float>() || is<double>();
}

inline std::shared_ptr<PhClass> PhVariant::getObjectRef() const {
  if (is<std::shared_ptr<PhClass>>())
    return std::get<std::shared_ptr<PhClass>>(_value);
  if (is<std::weak_ptr<PhClass>>())
    return std::get<std::weak_ptr<PhClass>>(_value).lock();
  return nullptr;
}

inline std::weak_ptr<PhClass> PhVariant::getWeakRef() const {
  if (is<std::shared_ptr<PhClass>>())
    return std::get<std::shared_ptr<PhClass>>(_value);
  if (is<std::weak_ptr<PhClass>>())
    return std::get<std::weak_ptr<PhClass>>(_value);
  return {};
}

constexpr bool PhVariant::isDirty() const noexcept { return _isDirty; }
inline void PhVariant::clearDirty() noexcept { _isDirty = false; }
inline void PhVariant::markDirty() noexcept { _isDirty = true; }

constexpr PhVariant::ValueType PhVariant::getValueType() const {
  if (std::holds_alternative<std::monostate>(_value))
    return ValueType::INVALID;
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
  if (is<std::shared_ptr<PhClass>>())
    return ValueType::OBJECT_SHARED;
  if (is<std::weak_ptr<PhClass>>())
    return ValueType::OBJECT_WEAK;
  return ValueType::INVALID;
}

inline PhVariant &PhVariant::operator+=(const PhVariant &other) {
  return *this = *this + other;
}
inline PhVariant &PhVariant::operator-=(const PhVariant &other) {
  return *this = *this - other;
}
inline PhVariant &PhVariant::operator*=(const PhVariant &other) {
  return *this = *this * other;
}
inline PhVariant &PhVariant::operator/=(const PhVariant &other) {
  return *this = *this / other;
}
inline PhVariant &PhVariant::operator++() { return *this += 1; }
inline PhVariant PhVariant::operator++(int) {
  PhVariant temp = *this;
  ++(*this);
  return temp;
}
inline PhVariant &PhVariant::operator--() { return *this -= 1; }
inline PhVariant PhVariant::operator--(int) {
  PhVariant temp = *this;
  --(*this);
  return temp;
}

//==============================================================================
// FREE FUNCTION IMPLEMENTATIONS
//==============================================================================

inline auto operator<=>(const PhVariant &lhs, const PhVariant &rhs) {
  return std::visit(
      [](auto &&a, auto &&b) -> std::partial_ordering {
        using T1 = std::decay_t<decltype(a)>;
        using T2 = std::decay_t<decltype(b)>;

        if constexpr (std::is_same_v<T1, std::monostate> ||
                      std::is_same_v<T2, std::monostate>) {
          if (std::is_same_v<T1, T2>) {
            return std::partial_ordering::equivalent;
          }
          return std::partial_ordering::unordered;
        } else if constexpr (std::is_arithmetic_v<T1> &&
                             std::is_arithmetic_v<T2>) {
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

inline bool operator==(const PhVariant &lhs, const PhVariant &rhs) {
  return (lhs <=> rhs) == 0;
}

inline PhVariant operator+(const PhVariant &lhs, const PhVariant &rhs) {
  return std::visit(
      [&](auto &&a, auto &&b) -> PhVariant {
        if (!lhs.isValid() || !rhs.isValid()) {
          throw std::runtime_error(
              "Invalid types for addition (one is invalid)");
        }
        if constexpr (std::is_same_v<std::decay_t<decltype(a)>, std::string> ||
                      std::is_same_v<std::decay_t<decltype(b)>, std::string>) {
          return PhVariant(lhs.toString() + rhs.toString());
        } else if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                             std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhVariant(static_cast<double>(a) + static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for addition");
      },
      lhs._value, rhs._value);
}

inline PhVariant operator-(const PhVariant &lhs, const PhVariant &rhs) {
  return std::visit(
      [&](auto &&a, auto &&b) -> PhVariant {
        if (!lhs.isValid() || !rhs.isValid()) {
          throw std::runtime_error(
              "Invalid types for subtraction (one is invalid)");
        }
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhVariant(static_cast<double>(a) - static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for subtraction");
      },
      lhs._value, rhs._value);
}

inline PhVariant operator*(const PhVariant &lhs, const PhVariant &rhs) {
  return std::visit(
      [&](auto &&a, auto &&b) -> PhVariant {
        if (!lhs.isValid() || !rhs.isValid()) {
          throw std::runtime_error(
              "Invalid types for multiplication (one is invalid)");
        }
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          return PhVariant(static_cast<double>(a) * static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for multiplication");
      },
      lhs._value, rhs._value);
}

inline PhVariant operator/(const PhVariant &lhs, const PhVariant &rhs) {
  return std::visit(
      [&](auto &&a, auto &&b) -> PhVariant {
        if (!lhs.isValid() || !rhs.isValid()) {
          throw std::runtime_error(
              "Invalid types for division (one is invalid)");
        }
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(a)>> &&
                      std::is_arithmetic_v<std::decay_t<decltype(b)>>) {
          if (static_cast<double>(b) == 0.0)
            throw std::runtime_error("Division by zero");
          return PhVariant(static_cast<double>(a) / static_cast<double>(b));
        }
        throw std::runtime_error("Invalid types for division");
      },
      lhs._value, rhs._value);
}

inline std::ostream &operator<<(std::ostream &os, const PhVariant &prop) {
  os << prop.toString();
  return os;
}
