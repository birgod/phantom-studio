#pragma once

#include <charconv>
#include <compare>
#include <cstdint>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <variant>

// Concept for types that can be held in a smart pointer.
template <typename T>
concept PhObjectType = !std::is_function_v<T>;

// Concept for basic types directly storable in PhVariant
template <typename T>
concept PhVariantBasicType =
    std::is_same_v<T, bool> || std::is_same_v<T, int8_t> ||
    std::is_same_v<T, int16_t> || std::is_same_v<T, int32_t> ||
    std::is_same_v<T, int64_t> || std::is_same_v<T, uint8_t> ||
    std::is_same_v<T, uint16_t> || std::is_same_v<T, uint32_t> ||
    std::is_same_v<T, uint64_t> || std::is_same_v<T, float> ||
    std::is_same_v<T, double> || std::is_same_v<T, std::string>;

// Internal holders to store pointer and type information
struct PhObjectHolder {
  std::shared_ptr<void> ptr;
  const std::type_info *type_info;
};

struct PhWeakObjectHolder {
  std::weak_ptr<void> ptr;
  const std::type_info *type_info;
};

struct PhRawPointerHolder {
  void *ptr;
  const std::type_info *type_info;
  bool is_const;
};

// Concept for smart pointer types
template <typename T>
concept PhVariantSmartPtrType =
    std::is_same_v<T, PhObjectHolder> || std::is_same_v<T, PhWeakObjectHolder>;

// Concept for pointer holder types
template <typename T>
concept PhVariantPointerType =
    PhVariantSmartPtrType<T> || std::is_same_v<T, PhRawPointerHolder>;

// Combined concept for all variant types
template <typename T>
concept PhVariantType = PhVariantBasicType<T> || PhVariantPointerType<T>;

/// A class for holding a variant of property types with type-safe operations
class PhVariant {
public:
  // Store object pointers with their type_info for accurate checking
  using Value =
      std::variant<std::monostate, std::nullptr_t, bool, int8_t, int16_t,
                   int32_t, int64_t, uint8_t, uint16_t, uint32_t, uint64_t,
                   float, double, std::string, PhObjectHolder,
                   PhWeakObjectHolder, PhRawPointerHolder>;

  enum class ValueType : uint8_t {
    INVALID,
    NULLPTR,
    BOOL,
    INT8,
    INT16,
    INT32,
    INT64,
    UINT8,
    UINT16,
    UINT32,
    UINT64,
    FLOAT,
    DOUBLE,
    STRING,
    OBJECT_SHARED,
    OBJECT_WEAK,
    OBJECT_RAW,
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

  PhVariant(bool value);
  PhVariant(int8_t value);
  PhVariant(int16_t value);
  PhVariant(int32_t value);
  PhVariant(int64_t value);
  PhVariant(uint8_t value);
  PhVariant(uint16_t value);
  PhVariant(uint32_t value);
  PhVariant(uint64_t value);
  PhVariant(float value);
  PhVariant(double value);
  PhVariant(const std::string &value);
  PhVariant(std::string &&value);
  PhVariant(const char *value);

  template <PhObjectType T> PhVariant(const std::shared_ptr<T> &value);
  template <PhObjectType T> PhVariant(std::shared_ptr<T> &&value);
  template <PhObjectType T> PhVariant(const std::weak_ptr<T> &value);
  template <PhObjectType T> PhVariant(std::weak_ptr<T> &&value);
  template <PhObjectType T> PhVariant(T *value);
  template <PhObjectType T> PhVariant(const T *value);

  PhVariant &operator=(bool value);
  PhVariant &operator=(int8_t value);
  PhVariant &operator=(int16_t value);
  PhVariant &operator=(int32_t value);
  PhVariant &operator=(int64_t value);
  PhVariant &operator=(uint8_t value);
  PhVariant &operator=(uint16_t value);
  PhVariant &operator=(uint32_t value);
  PhVariant &operator=(uint64_t value);
  PhVariant &operator=(float value);
  PhVariant &operator=(double value);
  PhVariant &operator=(const std::string &value);
  PhVariant &operator=(std::string &&value);
  PhVariant &operator=(const char *value);
  PhVariant &operator=(std::nullptr_t);

  template <PhObjectType T>
  PhVariant &operator=(const std::shared_ptr<T> &value);
  template <PhObjectType T> PhVariant &operator=(std::shared_ptr<T> &&value);
  template <PhObjectType T> PhVariant &operator=(const std::weak_ptr<T> &value);
  template <PhObjectType T> PhVariant &operator=(std::weak_ptr<T> &&value);

  //
  // Value Access & Conversion
  //
  void setValue(bool value);
  void setValue(int8_t value);
  void setValue(int16_t value);
  void setValue(int32_t value);
  void setValue(int64_t value);
  void setValue(uint8_t value);
  void setValue(uint16_t value);
  void setValue(uint32_t value);
  void setValue(uint64_t value);
  void setValue(float value);
  void setValue(double value);
  void setValue(const std::string &value);
  void setValue(std::string &&value);
  void setValue(const char *value);

  template <PhObjectType T> void setValue(const std::shared_ptr<T> &value);
  template <PhObjectType T> void setValue(std::shared_ptr<T> &&value);
  template <PhObjectType T> void setValue(const std::weak_ptr<T> &value);
  template <PhObjectType T> void setValue(std::weak_ptr<T> &&value);

  const std::type_info &getTypeInfo() const;
  std::type_index getTypeIndex() const;
  template <typename T> T getValue() const;
  template <PhObjectType T> std::shared_ptr<T> getAs() const;
  template <PhObjectType T> std::weak_ptr<T> getWeakAs() const;
  template <typename T> T &getReference() const;
  template <typename T> const T &getConstReference() const;

  static PhVariant fromSharedPtr(const std::shared_ptr<void> &ptr,
                                 const std::type_info *typeInfo);
  static PhVariant fromSharedPtr(std::shared_ptr<void> &&ptr,
                                 const std::type_info *typeInfo);
  static PhVariant fromWeakPtr(const std::weak_ptr<void> &ptr,
                               const std::type_info *typeInfo);
  static PhVariant fromWeakPtr(std::weak_ptr<void> &&ptr,
                               const std::type_info *typeInfo);
  template <typename T> static PhVariant fromReference(T &ref);
  template <typename T> static PhVariant fromConstReference(const T &ref);

  bool toBool() const;
  int8_t toInt8() const;
  int16_t toInt16() const;
  int32_t toInt32() const;
  int64_t toInt64() const;
  uint8_t toUInt8() const;
  uint16_t toUInt16() const;
  uint32_t toUInt32() const;
  uint64_t toUInt64() const;
  float toFloat() const;
  double toDouble() const;
  std::string toString() const;
  std::shared_ptr<void> toSharedPtr() const;

  // Generic conversions for all integer/floating point types
  int64_t toInteger() const;
  double toReal() const;

  explicit operator bool() const;
  explicit operator int8_t() const;
  explicit operator int16_t() const;
  explicit operator int32_t() const;
  explicit operator int64_t() const;
  explicit operator uint8_t() const;
  explicit operator uint16_t() const;
  explicit operator uint32_t() const;
  explicit operator uint64_t() const;
  explicit operator float() const;
  explicit operator double() const;
  explicit operator std::string() const;
  explicit operator std::shared_ptr<void>() const;

  //
  // Type Checking & State
  //
  constexpr bool isValid() const noexcept;
  constexpr bool isNull() const noexcept;
  template <PhVariantType T> constexpr bool is() const noexcept;
  constexpr bool isBool() const noexcept;
  constexpr bool isInt8() const noexcept;
  constexpr bool isInt16() const noexcept;
  constexpr bool isInt32() const noexcept;
  constexpr bool isInt64() const noexcept;
  constexpr bool isUInt8() const noexcept;
  constexpr bool isUInt16() const noexcept;
  constexpr bool isUInt32() const noexcept;
  constexpr bool isUInt64() const noexcept;
  constexpr bool isFloat() const noexcept;
  constexpr bool isDouble() const noexcept;
  constexpr bool isString() const noexcept;
  constexpr bool isObjectRef() const noexcept;
  constexpr bool isRawRef() const noexcept;
  constexpr bool isNumeric() const noexcept;

  // Check for any integer or floating point type
  constexpr bool isInteger() const noexcept;
  constexpr bool isReal() const noexcept;

  template <PhObjectType T> bool holdsType() const;

  std::shared_ptr<void> getObjectRef() const;
  std::weak_ptr<void> getWeakRef() const;
  void *getRawPtr() const;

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
inline PhVariant::PhVariant(std::nullptr_t) : _value(nullptr) {}

inline PhVariant::PhVariant(bool value) : _value(value) {}
inline PhVariant::PhVariant(int8_t value) : _value(value) {}
inline PhVariant::PhVariant(int16_t value) : _value(value) {}
inline PhVariant::PhVariant(int32_t value) : _value(value) {}
inline PhVariant::PhVariant(int64_t value) : _value(value) {}
inline PhVariant::PhVariant(uint8_t value) : _value(value) {}
inline PhVariant::PhVariant(uint16_t value) : _value(value) {}
inline PhVariant::PhVariant(uint32_t value) : _value(value) {}
inline PhVariant::PhVariant(uint64_t value) : _value(value) {}
inline PhVariant::PhVariant(float value) : _value(value) {}
inline PhVariant::PhVariant(double value) : _value(value) {}
inline PhVariant::PhVariant(const std::string &value) : _value(value) {}
inline PhVariant::PhVariant(std::string &&value) : _value(std::move(value)) {}
inline PhVariant::PhVariant(const char *value) : _value(std::string(value)) {}

template <PhObjectType T>
inline PhVariant::PhVariant(const std::shared_ptr<T> &value)
    : _value(PhObjectHolder{std::static_pointer_cast<void>(value),
                            value ? &typeid(*value) : &typeid(T)}) {}

template <PhObjectType T>
inline PhVariant::PhVariant(std::shared_ptr<T> &&value)
    : _value(PhObjectHolder{std::static_pointer_cast<void>(std::move(value)),
                            value ? &typeid(*value) : &typeid(T)}) {}

template <PhObjectType T>
inline PhVariant::PhVariant(const std::weak_ptr<T> &value)
    : _value(PhWeakObjectHolder{value, &typeid(T)}) {}

template <PhObjectType T>
inline PhVariant::PhVariant(std::weak_ptr<T> &&value)
    : _value(PhWeakObjectHolder{std::move(value), &typeid(T)}) {}

template <PhObjectType T> inline PhVariant::PhVariant(T *value) {
  if constexpr (std::is_void_v<T>) {
    _value = PhRawPointerHolder{value, &typeid(void), false};
  } else {
    _value =
        PhRawPointerHolder{value, value ? &typeid(*value) : &typeid(T), false};
  }
}

template <PhObjectType T> inline PhVariant::PhVariant(const T *value) {
  if constexpr (std::is_void_v<T>) {
    _value = PhRawPointerHolder{const_cast<T *>(value), &typeid(void), true};
  } else {
    _value = PhRawPointerHolder{const_cast<T *>(value),
                                value ? &typeid(*value) : &typeid(T), true};
  }
}

inline PhVariant &PhVariant::operator=(bool value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(int8_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(int16_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(int32_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(int64_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(uint8_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(uint16_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(uint32_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(uint64_t value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(float value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(double value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(const std::string &value) {
  _value = value;
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(std::string &&value) {
  _value = std::move(value);
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(const char *value) {
  _value = std::string(value);
  markDirty();
  return *this;
}
inline PhVariant &PhVariant::operator=(std::nullptr_t) {
  _value = nullptr;
  markDirty();
  return *this;
}

template <PhObjectType T>
inline PhVariant &PhVariant::operator=(const std::shared_ptr<T> &value) {
  _value = PhObjectHolder{std::static_pointer_cast<void>(value),
                          value ? &typeid(*value) : &typeid(T)};
  markDirty();
  return *this;
}

template <PhObjectType T>
inline PhVariant &PhVariant::operator=(std::shared_ptr<T> &&value) {
  _value = PhObjectHolder{std::static_pointer_cast<void>(std::move(value)),
                          value ? &typeid(*value) : &typeid(T)};
  markDirty();
  return *this;
}

template <PhObjectType T>
inline PhVariant &PhVariant::operator=(const std::weak_ptr<T> &value) {
  _value = PhWeakObjectHolder{value, &typeid(T)};
  markDirty();
  return *this;
}

template <PhObjectType T>
inline PhVariant &PhVariant::operator=(std::weak_ptr<T> &&value) {
  _value = PhWeakObjectHolder{std::move(value), &typeid(T)};
  markDirty();
  return *this;
}

inline void PhVariant::setValue(bool value) { *this = value; }
inline void PhVariant::setValue(int8_t value) { *this = value; }
inline void PhVariant::setValue(int16_t value) { *this = value; }
inline void PhVariant::setValue(int32_t value) { *this = value; }
inline void PhVariant::setValue(int64_t value) { *this = value; }
inline void PhVariant::setValue(uint8_t value) { *this = value; }
inline void PhVariant::setValue(uint16_t value) { *this = value; }
inline void PhVariant::setValue(uint32_t value) { *this = value; }
inline void PhVariant::setValue(uint64_t value) { *this = value; }
inline void PhVariant::setValue(float value) { *this = value; }
inline void PhVariant::setValue(double value) { *this = value; }
inline void PhVariant::setValue(const std::string &value) { *this = value; }
inline void PhVariant::setValue(std::string &&value) {
  *this = std::move(value);
}
inline void PhVariant::setValue(const char *value) { *this = value; }

template <PhObjectType T>
inline void PhVariant::setValue(const std::shared_ptr<T> &value) {
  *this = value;
}
template <PhObjectType T>
inline void PhVariant::setValue(std::shared_ptr<T> &&value) {
  *this = std::move(value);
}
template <PhObjectType T>
inline void PhVariant::setValue(const std::weak_ptr<T> &value) {
  *this = value;
}
template <PhObjectType T>
inline void PhVariant::setValue(std::weak_ptr<T> &&value) {
  *this = std::move(value);
}

inline const std::type_info &PhVariant::getTypeInfo() const {
  return std::visit(
      [](auto &&arg) -> const std::type_info & {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, PhObjectHolder> ||
                      std::is_same_v<T, PhWeakObjectHolder> ||
                      std::is_same_v<T, PhRawPointerHolder>) {
          if (arg.type_info) {
            return *arg.type_info;
          }
          return typeid(void);
        } else {
          return typeid(T);
        }
      },
      _value);
}

inline std::type_index PhVariant::getTypeIndex() const {
  return std::type_index(getTypeInfo());
}

template <typename T> inline T PhVariant::getValue() const {
  if (isNull() || !isValid()) {
    throw std::bad_variant_access();
  }

  if constexpr (std::is_pointer_v<T>) {
    using ExpectedType = std::remove_pointer_t<T>;
    constexpr bool requesting_const = std::is_const_v<ExpectedType>;
    using NonConstExpected = std::remove_const_t<ExpectedType>;

    if (const auto *holder = std::get_if<PhRawPointerHolder>(&_value)) {
      // Type check (ignore const difference)
      if (holder->type_info && *holder->type_info != typeid(NonConstExpected)) {
        throw std::bad_variant_access();
      }

      // Const safety check
      if (holder->is_const && !requesting_const) {
        throw std::runtime_error("Cannot remove const qualifier");
      }

      return static_cast<T>(holder->ptr);
    }

    if (const auto *holder = std::get_if<PhObjectHolder>(&_value)) {
      // Type check
      if (holder->type_info && *holder->type_info != typeid(NonConstExpected)) {
        throw std::bad_variant_access();
      }

      if (auto casted =
              std::static_pointer_cast<NonConstExpected>(holder->ptr)) {
        return casted.get();
      }
    }

    throw std::bad_variant_access();
  }

  // Handle size_t specially
  if constexpr (std::is_same_v<T, size_t>) {
    if (std::holds_alternative<uint64_t>(_value)) {
      return static_cast<size_t>(std::get<uint64_t>(_value));
    }
    throw std::bad_variant_access();
  }

  // For non-pointer types stored directly in variant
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

  if constexpr (std::is_same_v<T, std::string>) {
    if (std::holds_alternative<std::string>(_value)) {
      return std::get<std::string>(_value);
    }
    throw std::bad_variant_access();
  }

  throw std::bad_variant_access();
}

template <PhObjectType T> inline std::shared_ptr<T> PhVariant::getAs() const {
  if (holdsType<T>()) {
    if (auto base = getObjectRef()) {
      return std::static_pointer_cast<T>(base);
    }
  }
  return nullptr;
}

template <PhObjectType T> inline std::weak_ptr<T> PhVariant::getWeakAs() const {
  if (holdsType<T>()) {
    if (auto weak = getWeakRef(); !weak.expired()) {
      if (auto base = weak.lock()) {
        return std::static_pointer_cast<T>(base);
      }
    }
  }
  return {};
}

template <typename T> inline T &PhVariant::getReference() const {
  if (const auto *holder = std::get_if<PhRawPointerHolder>(&_value)) {
    if (holder->type_info && *holder->type_info == typeid(T)) {
      return *static_cast<T *>(holder->ptr);
    }
  }
  throw std::bad_variant_access();
}

template <typename T> inline const T &PhVariant::getConstReference() const {
  if (const auto *holder = std::get_if<PhRawPointerHolder>(&_value)) {
    if (holder->type_info && *holder->type_info == typeid(T)) {
      return *static_cast<const T *>(holder->ptr);
    }
  }
  throw std::bad_variant_access();
}

inline PhVariant PhVariant::fromSharedPtr(const std::shared_ptr<void> &ptr,
                                          const std::type_info *typeInfo) {
  PhVariant result;
  result._value = PhObjectHolder{ptr, typeInfo};
  return result;
}

inline PhVariant PhVariant::fromSharedPtr(std::shared_ptr<void> &&ptr,
                                          const std::type_info *typeInfo) {
  PhVariant result;
  result._value = PhObjectHolder{std::move(ptr), typeInfo};
  return result;
}

inline PhVariant PhVariant::fromWeakPtr(const std::weak_ptr<void> &ptr,
                                        const std::type_info *typeInfo) {
  PhVariant result;
  result._value = PhWeakObjectHolder{ptr, typeInfo};
  return result;
}

inline PhVariant PhVariant::fromWeakPtr(std::weak_ptr<void> &&ptr,
                                        const std::type_info *typeInfo) {
  PhVariant result;
  result._value = PhWeakObjectHolder{std::move(ptr), typeInfo};
  return result;
}

template <typename T> inline PhVariant PhVariant::fromReference(T &ref) {
  PhVariant result;
  result._value = PhRawPointerHolder{&ref, &typeid(T)};
  return result;
}

template <typename T>
inline PhVariant PhVariant::fromConstReference(const T &ref) {
  PhVariant result;
  // const_cast for storage, but getConstReference() enforces const access
  result._value = PhRawPointerHolder{const_cast<T *>(&ref), &typeid(T)};
  return result;
}

template <PhObjectType T> inline bool PhVariant::holdsType() const {
  if (const auto *holder = std::get_if<PhObjectHolder>(&_value)) {
    return holder->type_info && (*holder->type_info == typeid(T));
  }
  if (const auto *holder = std::get_if<PhWeakObjectHolder>(&_value)) {
    return holder->type_info && (*holder->type_info == typeid(T));
  }
  if (const auto *holder = std::get_if<PhRawPointerHolder>(&_value)) {
    return holder->type_info && (*holder->type_info == typeid(T));
  }
  return false;
}

inline PhVariant::operator bool() const { return getValue<bool>(); }
inline PhVariant::operator int8_t() const { return getValue<int8_t>(); }
inline PhVariant::operator int16_t() const { return getValue<int16_t>(); }
inline PhVariant::operator int32_t() const { return getValue<int32_t>(); }
inline PhVariant::operator int64_t() const { return getValue<int64_t>(); }
inline PhVariant::operator uint8_t() const { return getValue<uint8_t>(); }
inline PhVariant::operator uint16_t() const { return getValue<uint16_t>(); }
inline PhVariant::operator uint32_t() const { return getValue<uint32_t>(); }
inline PhVariant::operator uint64_t() const { return getValue<uint64_t>(); }
inline PhVariant::operator float() const { return getValue<float>(); }
inline PhVariant::operator double() const { return getValue<double>(); }
inline PhVariant::operator std::string() const {
  return getValue<std::string>();
}
inline PhVariant::operator std::shared_ptr<void>() const {
  return getObjectRef();
}

inline bool PhVariant::toBool() const { return getValue<bool>(); }
inline int8_t PhVariant::toInt8() const { return getValue<int8_t>(); }
inline int16_t PhVariant::toInt16() const { return getValue<int16_t>(); }
inline int32_t PhVariant::toInt32() const { return getValue<int32_t>(); }
inline int64_t PhVariant::toInt64() const { return getValue<int64_t>(); }
inline uint8_t PhVariant::toUInt8() const { return getValue<uint8_t>(); }
inline uint16_t PhVariant::toUInt16() const { return getValue<uint16_t>(); }
inline uint32_t PhVariant::toUInt32() const { return getValue<uint32_t>(); }
inline uint64_t PhVariant::toUInt64() const { return getValue<uint64_t>(); }
inline float PhVariant::toFloat() const { return getValue<float>(); }
inline double PhVariant::toDouble() const { return getValue<double>(); }
inline std::shared_ptr<void> PhVariant::toSharedPtr() const {
  return getObjectRef();
}

inline int64_t PhVariant::toInteger() const {
  if (!isValid() || isNull()) {
    return 0;
  }

  return std::visit(
      [](auto &&arg) -> int64_t {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
          return static_cast<int64_t>(arg);
        } else if constexpr (std::is_same_v<T, std::string>) {
          int64_t result = 0;
          const auto last = arg.data() + arg.size();
          const auto res = std::from_chars(arg.data(), last, result);
          if (res.ec == std::errc()) {
            return result;
          }
          return 0;
        }
        return 0;
      },
      _value);
}

inline double PhVariant::toReal() const {
  if (!isValid() || isNull()) {
    return 0.0;
  }

  return std::visit(
      [](auto &&arg) -> double {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
          return static_cast<double>(arg);
        } else if constexpr (std::is_same_v<T, std::string>) {
          double result = 0.0;
          const auto last = arg.data() + arg.size();
          const auto res = std::from_chars(arg.data(), last, result);
          if (res.ec == std::errc()) {
            return result;
          }
          return 0.0;
        }
        return 0.0;
      },
      _value);
}

constexpr bool PhVariant::isValid() const noexcept {
  return !std::holds_alternative<std::monostate>(_value);
}
constexpr bool PhVariant::isNull() const noexcept {
  return std::holds_alternative<std::nullptr_t>(_value);
}
template <PhVariantType T> constexpr bool PhVariant::is() const noexcept {
  return std::holds_alternative<T>(_value);
}
constexpr bool PhVariant::isBool() const noexcept { return is<bool>(); }
constexpr bool PhVariant::isInt8() const noexcept { return is<int8_t>(); }
constexpr bool PhVariant::isInt16() const noexcept { return is<int16_t>(); }
constexpr bool PhVariant::isInt32() const noexcept { return is<int32_t>(); }
constexpr bool PhVariant::isInt64() const noexcept { return is<int64_t>(); }
constexpr bool PhVariant::isUInt8() const noexcept { return is<uint8_t>(); }
constexpr bool PhVariant::isUInt16() const noexcept { return is<uint16_t>(); }
constexpr bool PhVariant::isUInt32() const noexcept { return is<uint32_t>(); }
constexpr bool PhVariant::isUInt64() const noexcept { return is<uint64_t>(); }
constexpr bool PhVariant::isFloat() const noexcept { return is<float>(); }
constexpr bool PhVariant::isDouble() const noexcept { return is<double>(); }
constexpr bool PhVariant::isString() const noexcept {
  return is<std::string>();
}
constexpr bool PhVariant::isObjectRef() const noexcept {
  return std::holds_alternative<PhObjectHolder>(_value) ||
         std::holds_alternative<PhWeakObjectHolder>(_value);
}
constexpr bool PhVariant::isRawRef() const noexcept {
  return std::holds_alternative<PhRawPointerHolder>(_value);
}
constexpr bool PhVariant::isNumeric() const noexcept {
  return is<int8_t>() || is<int16_t>() || is<int32_t>() || is<int64_t>() ||
         is<uint8_t>() || is<uint16_t>() || is<uint32_t>() || is<uint64_t>() ||
         is<float>() || is<double>();
}

constexpr bool PhVariant::isInteger() const noexcept {
  return is<int8_t>() || is<int16_t>() || is<int32_t>() || is<int64_t>() ||
         is<uint8_t>() || is<uint16_t>() || is<uint32_t>() || is<uint64_t>();
}

constexpr bool PhVariant::isReal() const noexcept {
  return is<float>() || is<double>();
}

inline std::shared_ptr<void> PhVariant::getObjectRef() const {
  if (const auto *holder = std::get_if<PhObjectHolder>(&_value))
    return holder->ptr;
  if (const auto *holder = std::get_if<PhWeakObjectHolder>(&_value))
    return holder->ptr.lock();
  return nullptr;
}

inline std::weak_ptr<void> PhVariant::getWeakRef() const {
  if (const auto *holder = std::get_if<PhObjectHolder>(&_value))
    return holder->ptr;
  if (const auto *holder = std::get_if<PhWeakObjectHolder>(&_value))
    return holder->ptr;
  return {};
}

inline void *PhVariant::getRawPtr() const {
  if (const auto *holder = std::get_if<PhRawPointerHolder>(&_value))
    return holder->ptr;
  return nullptr;
}

constexpr bool PhVariant::isDirty() const noexcept { return _isDirty; }
inline void PhVariant::clearDirty() noexcept { _isDirty = false; }
inline void PhVariant::markDirty() noexcept { _isDirty = true; }

constexpr PhVariant::ValueType PhVariant::getValueType() const {
  if (std::holds_alternative<std::monostate>(_value))
    return ValueType::INVALID;
  if (isNull())
    return ValueType::NULLPTR;
  if (is<bool>())
    return ValueType::BOOL;
  if (is<int8_t>())
    return ValueType::INT8;
  if (is<int16_t>())
    return ValueType::INT16;
  if (is<int32_t>())
    return ValueType::INT32;
  if (is<int64_t>())
    return ValueType::INT64;
  if (is<uint8_t>())
    return ValueType::UINT8;
  if (is<uint16_t>())
    return ValueType::UINT16;
  if (is<uint32_t>())
    return ValueType::UINT32;
  if (is<uint64_t>())
    return ValueType::UINT64;
  if (is<float>())
    return ValueType::FLOAT;
  if (is<double>())
    return ValueType::DOUBLE;
  if (is<std::string>())
    return ValueType::STRING;
  if (is<PhObjectHolder>())
    return ValueType::OBJECT_SHARED;
  if (is<PhWeakObjectHolder>())
    return ValueType::OBJECT_WEAK;
  if (is<PhRawPointerHolder>())
    return ValueType::OBJECT_RAW;
  return ValueType::INVALID;
}

template <typename T> inline bool PhVariant::operator==(const T &other) const {
  if (!isValid() || isNull())
    return false;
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

inline bool PhVariant::operator==(std::nullptr_t) const { return isNull(); }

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
          if (std::is_same_v<T1, T2>)
            return std::partial_ordering::equivalent;
          return std::partial_ordering::unordered;
        }
        if constexpr (std::is_same_v<T1, std::nullptr_t> ||
                      std::is_same_v<T2, std::nullptr_t>) {
          if (std::is_same_v<T1, T2>)
            return std::partial_ordering::equivalent;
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
        if (!lhs.isValid() || !rhs.isValid() || lhs.isNull() || rhs.isNull()) {
          throw std::runtime_error(
              "Invalid types for addition (one is invalid or null)");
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
        if (!lhs.isValid() || !rhs.isValid() || lhs.isNull() || rhs.isNull()) {
          throw std::runtime_error(
              "Invalid types for subtraction (one is invalid or null)");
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
        if (!lhs.isValid() || !rhs.isValid() || lhs.isNull() || rhs.isNull()) {
          throw std::runtime_error(
              "Invalid types for multiplication (one is invalid or null)");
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
        if (!lhs.isValid() || !rhs.isValid() || lhs.isNull() || rhs.isNull()) {
          throw std::runtime_error(
              "Invalid types for division (one is invalid or null)");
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

inline std::string PhVariant::toString() const {
  return std::visit(
      [](auto &&arg) -> std::string {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return "[invalid]";
        } else if constexpr (std::is_same_v<T, std::nullptr_t>) {
          return "[null]";
        } else if constexpr (std::is_same_v<T, bool>) {
          return arg ? "true" : "false";
        } else if constexpr (std::is_same_v<T, std::string>) {
          return arg;
        } else if constexpr (std::is_same_v<T, PhObjectHolder>) {
          if (!arg.ptr) {
            return "[null]";
          }
          std::stringstream ss;
          ss << "[object @ " << arg.ptr.get() << "]";
          return ss.str();
        } else if constexpr (std::is_same_v<T, PhWeakObjectHolder>) {
          if (arg.ptr.expired()) {
            return "[expired]";
          }
          if (auto locked = arg.ptr.lock()) {
            std::stringstream ss;
            ss << "[object @ " << locked.get() << "]";
            return ss.str();
          }
          return "[null]";
        } else if constexpr (std::is_same_v<T, PhRawPointerHolder>) {
          if (!arg.ptr) {
            return "[null]";
          }
          std::stringstream ss;
          ss << "[raw ref @ " << arg.ptr << "]";
          return ss.str();
        } else {
          return std::to_string(arg);
        }
      },
      _value);
}
