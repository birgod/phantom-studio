#pragma once

#include <iostream>
#include <memory>
#include <string>
#include <variant>

class PhObject;

class PhProperty {
public:
  using BasicValue =
      std::variant<bool, int, int64_t, float, double, std::string>;
  using PropertyValue = std::variant<BasicValue, std::shared_ptr<PhObject>,
                                     std::weak_ptr<PhObject>>;

  enum class ValueType : uint8_t {
    BOOL = 0,
    INT = 1,
    INT64 = 2,
    FLOAT = 3,
    DOUBLE = 4,
    STRING = 5,
    OBJECT_SHARED = 6,
    OBJECT_WEAK = 7,
    INVALID = 255
  };

private:
  PropertyValue _propertyValue;
  mutable bool _isDirtyFlag = false;

public:
  // Constructors
  PhProperty();
  template <typename T> PhProperty(T &&value);
  PhProperty(const char *value);
  PhProperty(const PhProperty &other) = default;
  PhProperty(PhProperty &&other) noexcept = default;

  // Assignment operators
  PhProperty &operator=(bool value) noexcept;
  PhProperty &operator=(int value) noexcept;
  PhProperty &operator=(int64_t value) noexcept;
  PhProperty &operator=(float value) noexcept;
  PhProperty &operator=(double value) noexcept;
  PhProperty &operator=(const std::string &value);
  PhProperty &operator=(std::string &&value);
  PhProperty &operator=(const char *value);
  PhProperty &operator=(std::shared_ptr<PhObject> value);
  PhProperty &operator=(std::weak_ptr<PhObject> value);
  PhProperty &operator=(const PhProperty &other) = default;
  PhProperty &operator=(PhProperty &&other) noexcept = default;

  // Implicit conversion operators
  operator bool() const;
  operator int() const;
  operator int64_t() const;
  operator float() const;
  operator double() const;
  operator std::string() const;
  operator std::shared_ptr<PhObject>() const;

  // Arithmetic operators
  PhProperty operator+(const PhProperty &other) const;
  template <typename T> PhProperty operator+(T value) const;
  PhProperty operator-(const PhProperty &other) const;
  PhProperty operator*(const PhProperty &other) const;
  PhProperty operator/(const PhProperty &other) const;

  // Compound assignment operators
  PhProperty &operator+=(const PhProperty &other);
  PhProperty &operator-=(const PhProperty &other);
  PhProperty &operator*=(const PhProperty &other);
  PhProperty &operator/=(const PhProperty &other);
  template <typename T> PhProperty &operator+=(T value);

  // Increment/Decrement operators
  PhProperty &operator++();
  PhProperty operator++(int);
  PhProperty &operator--();
  PhProperty operator--(int);

  // Comparison operators
  bool operator==(const PhProperty &other) const;
  bool operator!=(const PhProperty &other) const;
  bool operator<(const PhProperty &other) const;
  bool operator<=(const PhProperty &other) const;
  bool operator>(const PhProperty &other) const;
  bool operator>=(const PhProperty &other) const;
  template <typename T> bool operator==(T value) const;

  // Stream operator
  friend std::ostream &operator<<(std::ostream &os, const PhProperty &prop);

  // Value access
  template <typename T> void setValue(T &&value);
  template <typename T> T getValue() const;
  template <typename T> T getValueOr(const T &defaultValue) const noexcept;

  // Object reference access
  std::shared_ptr<PhObject> getObjectRef() const;
  std::weak_ptr<PhObject> getWeakRef() const;

  // Dirty flag management
  bool isDirty() const;
  void clearDirty() const;
  void markDirty() const;

  // Type checking
  bool isBool() const;
  bool isInt() const;
  bool isInt64() const;
  bool isFloat() const;
  bool isDouble() const;
  bool isString() const;
  bool isObjectRef() const;
  bool isNumeric() const;

  // Utilities
  std::string getTypeString() const;
  std::string toString() const;
  bool isValid() const;
  ValueType getValueType() const;

private:
  template <typename T> bool isType() const;
  template <typename T> T convertToArithmetic(const BasicValue &value) const;
  template <typename Op>
  PhProperty performBinaryOperation(const PhProperty &other, Op op) const;
  template <typename Op>
  PhProperty performArithmeticOperation(const PhProperty &other, Op op) const;
  int compareValues(const PhProperty &other) const;
};
