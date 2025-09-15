#include "PhProperty.hpp"
#include <type_traits>

// Constructors
PhProperty::PhProperty() : _propertyValue(BasicValue{int{0}}) {}

template <typename T> PhProperty::PhProperty(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, PhProperty>) {
    _propertyValue = value._propertyValue;
  } else {
    setValue(std::forward<T>(value));
  }
}

PhProperty::PhProperty(const char *value) { setValue(std::string(value)); }

// Assignment operators
PhProperty &PhProperty::operator=(bool value) noexcept {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(int value) noexcept {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(int64_t value) noexcept {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(float value) noexcept {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(double value) noexcept {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(const std::string &value) {
  setValue(value);
  return *this;
}

PhProperty &PhProperty::operator=(std::string &&value) {
  setValue(std::move(value));
  return *this;
}

PhProperty &PhProperty::operator=(const char *value) {
  setValue(std::string(value));
  return *this;
}

PhProperty &PhProperty::operator=(std::shared_ptr<PhObject> value) {
  setValue(std::move(value));
  return *this;
}

PhProperty &PhProperty::operator=(std::weak_ptr<PhObject> value) {
  setValue(std::move(value));
  return *this;
}

// Implicit conversion operators
PhProperty::operator bool() const { return getValueOr<bool>(false); }

PhProperty::operator int() const { return getValueOr<int>(0); }

PhProperty::operator int64_t() const { return getValueOr<int64_t>(0); }

PhProperty::operator float() const { return getValueOr<float>(0.0f); }

PhProperty::operator double() const { return getValueOr<double>(0.0); }

PhProperty::operator std::string() const { return getValueOr<std::string>(""); }

PhProperty::operator std::shared_ptr<PhObject>() const {
  return getObjectRef();
}

// Arithmetic operators
PhProperty PhProperty::operator+(const PhProperty &other) const {
  return performBinaryOperation(
      other, [](const auto &a, const auto &b) { return a + b; });
}

template <typename T> PhProperty PhProperty::operator+(T value) const {
  PhProperty temp(value);
  return *this + temp;
}

PhProperty PhProperty::operator-(const PhProperty &other) const {
  if (isNumeric() && other.isNumeric()) {
    return performArithmeticOperation(
        other, [](const auto &a, const auto &b) { return a - b; });
  }
  throw std::runtime_error(
      "Subtraction not supported for this type combination");
}

PhProperty PhProperty::operator*(const PhProperty &other) const {
  if (isNumeric() && other.isNumeric()) {
    return performArithmeticOperation(
        other, [](const auto &a, const auto &b) { return a * b; });
  }
  throw std::runtime_error(
      "Multiplication not supported for this type combination");
}

PhProperty PhProperty::operator/(const PhProperty &other) const {
  if (isNumeric() && other.isNumeric()) {
    return performArithmeticOperation(other, [](const auto &a, const auto &b) {
      if (b == 0)
        throw std::runtime_error("Division by zero");
      return a / b;
    });
  }
  throw std::runtime_error("Division not supported for this type combination");
}

// Compound assignment operators
PhProperty &PhProperty::operator+=(const PhProperty &other) {
  *this = *this + other;
  markDirty();
  return *this;
}

PhProperty &PhProperty::operator-=(const PhProperty &other) {
  *this = *this - other;
  markDirty();
  return *this;
}

PhProperty &PhProperty::operator*=(const PhProperty &other) {
  *this = *this * other;
  markDirty();
  return *this;
}

PhProperty &PhProperty::operator/=(const PhProperty &other) {
  *this = *this / other;
  markDirty();
  return *this;
}

template <typename T> PhProperty &PhProperty::operator+=(T value) {
  *this += PhProperty(value);
  return *this;
}

// Increment/Decrement operators
PhProperty &PhProperty::operator++() {
  *this += 1;
  return *this;
}

PhProperty PhProperty::operator++(int) {
  PhProperty temp = *this;
  ++(*this);
  return temp;
}

PhProperty &PhProperty::operator--() {
  *this -= 1;
  return *this;
}

PhProperty PhProperty::operator--(int) {
  PhProperty temp = *this;
  --(*this);
  return temp;
}

// Comparison operators
bool PhProperty::operator==(const PhProperty &other) const {
  return compareValues(other) == 0;
}

bool PhProperty::operator!=(const PhProperty &other) const {
  return !(*this == other);
}

bool PhProperty::operator<(const PhProperty &other) const {
  return compareValues(other) < 0;
}

bool PhProperty::operator<=(const PhProperty &other) const {
  return compareValues(other) <= 0;
}

bool PhProperty::operator>(const PhProperty &other) const {
  return compareValues(other) > 0;
}

bool PhProperty::operator>=(const PhProperty &other) const {
  return compareValues(other) >= 0;
}

template <typename T> bool PhProperty::operator==(T value) const {
  try {
    return getValue<T>() == value;
  } catch (...) {
    return false;
  }
}

// Stream operator
std::ostream &operator<<(std::ostream &os, const PhProperty &prop) {
  os << prop.toString();
  return os;
}

// Value access
template <typename T> void PhProperty::setValue(T &&value) {
  if constexpr (std::is_same_v<std::decay_t<T>, PhProperty>) {
    _propertyValue = value._propertyValue;
  } else if constexpr (std::is_same_v<std::decay_t<T>,
                                      std::shared_ptr<PhObject>>) {
    _propertyValue = std::forward<T>(value);
  } else if constexpr (std::is_same_v<std::decay_t<T>,
                                      std::weak_ptr<PhObject>>) {
    _propertyValue = std::forward<T>(value);
  } else {
    _propertyValue = BasicValue{std::forward<T>(value)};
  }
  markDirty();
}

template <typename T> T PhProperty::getValue() const {
  using DecayedType = std::decay_t<T>;

  if (std::holds_alternative<BasicValue>(_propertyValue)) {
    const auto &basicValue = std::get<BasicValue>(_propertyValue);

    if (std::holds_alternative<DecayedType>(basicValue)) {
      if constexpr (std::is_same_v<T, DecayedType>) {
        return std::get<DecayedType>(basicValue);
      } else {
        return static_cast<T>(std::get<DecayedType>(basicValue));
      }
    }

    if constexpr (std::is_arithmetic_v<DecayedType>) {
      return convertToArithmetic<DecayedType>(basicValue);
    }
  } else if constexpr (std::is_same_v<DecayedType, std::shared_ptr<PhObject>>) {
    return getObjectRef();
  }

  throw std::runtime_error("Invalid type requested");
}

template <typename T>
T PhProperty::getValueOr(const T &defaultValue) const noexcept {
  try {
    using DecayedType = std::decay_t<T>;

    if (std::holds_alternative<BasicValue>(_propertyValue)) {
      const auto &basicValue = std::get<BasicValue>(_propertyValue);

      if (std::holds_alternative<DecayedType>(basicValue)) {
        return std::get<DecayedType>(basicValue);
      }

      if constexpr (std::is_arithmetic_v<DecayedType>) {
        return std::visit(
            [&defaultValue](const auto &val) -> T {
              using ValType = std::decay_t<decltype(val)>;
              if constexpr (std::is_arithmetic_v<ValType>) {
                return static_cast<T>(val);
              }
              return defaultValue;
            },
            basicValue);
      }
    }
  } catch (...) {
  }
  return defaultValue;
}

// Object reference access
std::shared_ptr<PhObject> PhProperty::getObjectRef() const {
  if (std::holds_alternative<std::shared_ptr<PhObject>>(_propertyValue)) {
    return std::get<std::shared_ptr<PhObject>>(_propertyValue);
  } else if (std::holds_alternative<std::weak_ptr<PhObject>>(_propertyValue)) {
    return std::get<std::weak_ptr<PhObject>>(_propertyValue).lock();
  }
  return nullptr;
}

std::weak_ptr<PhObject> PhProperty::getWeakRef() const {
  if (std::holds_alternative<std::weak_ptr<PhObject>>(_propertyValue)) {
    return std::get<std::weak_ptr<PhObject>>(_propertyValue);
  } else if (std::holds_alternative<std::shared_ptr<PhObject>>(
                 _propertyValue)) {
    return std::get<std::shared_ptr<PhObject>>(_propertyValue);
  }
  return {};
}

// Dirty flag management
bool PhProperty::isDirty() const { return _isDirtyFlag; }

void PhProperty::clearDirty() const { _isDirtyFlag = false; }

void PhProperty::markDirty() const { _isDirtyFlag = true; }

// Type checking
bool PhProperty::isBool() const { return isType<bool>(); }

bool PhProperty::isInt() const { return isType<int>(); }

bool PhProperty::isInt64() const { return isType<int64_t>(); }

bool PhProperty::isFloat() const { return isType<float>(); }

bool PhProperty::isDouble() const { return isType<double>(); }

bool PhProperty::isString() const { return isType<std::string>(); }

bool PhProperty::isObjectRef() const {
  return std::holds_alternative<std::shared_ptr<PhObject>>(_propertyValue) ||
         std::holds_alternative<std::weak_ptr<PhObject>>(_propertyValue);
}

bool PhProperty::isNumeric() const {
  return isInt() || isInt64() || isFloat() || isDouble();
}

// Utilities
std::string PhProperty::getTypeString() const {
  if (isBool())
    return "bool";
  if (isInt())
    return "int";
  if (isInt64())
    return "int64";
  if (isFloat())
    return "float";
  if (isDouble())
    return "double";
  if (isString())
    return "string";
  if (isObjectRef())
    return "object";
  return "unknown";
}

std::string PhProperty::toString() const {
  if (std::holds_alternative<BasicValue>(_propertyValue)) {
    const auto &basicValue = std::get<BasicValue>(_propertyValue);
    return std::visit(
        [](const auto &val) -> std::string {
          if constexpr (std::is_same_v<std::decay_t<decltype(val)>,
                                       std::string>) {
            return val;
          } else if constexpr (std::is_same_v<std::decay_t<decltype(val)>,
                                              bool>) {
            return val ? "true" : "false";
          } else {
            return std::to_string(val);
          }
        },
        basicValue);
  } else if (isObjectRef()) {
    auto obj = getObjectRef();
    return obj ? ("[Object]") : "[Object:null]";
  }
  return "[Unknown]";
}

bool PhProperty::isValid() const {
  if (isObjectRef()) {
    return getObjectRef() != nullptr;
  }
  return true;
}

PhProperty::ValueType PhProperty::getValueType() const {
  if (isBool())
    return ValueType::BOOL;
  if (isInt())
    return ValueType::INT;
  if (isInt64())
    return ValueType::INT64;
  if (isFloat())
    return ValueType::FLOAT;
  if (isDouble())
    return ValueType::DOUBLE;
  if (isString())
    return ValueType::STRING;
  if (std::holds_alternative<std::shared_ptr<PhObject>>(_propertyValue))
    return ValueType::OBJECT_SHARED;
  if (std::holds_alternative<std::weak_ptr<PhObject>>(_propertyValue))
    return ValueType::OBJECT_WEAK;
  return ValueType::INVALID;
}

// Private methods
template <typename T> bool PhProperty::isType() const {
  using DecayedType = std::decay_t<T>;

  if (std::holds_alternative<BasicValue>(_propertyValue)) {
    const auto &basicValue = std::get<BasicValue>(_propertyValue);
    return std::holds_alternative<DecayedType>(basicValue);
  }
  return false;
}

template <typename T>
T PhProperty::convertToArithmetic(const BasicValue &value) const {
  using DecayedType = std::decay_t<T>;

  return std::visit(
      [](const auto &val) -> DecayedType {
        using ValType = std::decay_t<decltype(val)>;

        if constexpr (std::is_arithmetic_v<ValType>) {
          return static_cast<DecayedType>(val);
        } else {
          throw std::runtime_error("Cannot convert to arithmetic type");
        }
      },
      value);
}

template <typename Op>
PhProperty PhProperty::performArithmeticOperation(const PhProperty &other,
                                                  Op op) const {
  if (isDouble() || other.isDouble()) {
    return PhProperty(
        op(getValueOr<double>(0.0), other.getValueOr<double>(0.0)));
  } else if (isFloat() || other.isFloat()) {
    return PhProperty(
        op(getValueOr<float>(0.0f), other.getValueOr<float>(0.0f)));
  } else if (isInt64() || other.isInt64()) {
    return PhProperty(op(getValueOr<int64_t>(0), other.getValueOr<int64_t>(0)));
  } else {
    return PhProperty(op(getValueOr<int>(0), other.getValueOr<int>(0)));
  }
}

template <typename Op>
PhProperty PhProperty::performBinaryOperation(const PhProperty &other,
                                              Op op) const {
  if (isNumeric() && other.isNumeric()) {
    return performArithmeticOperation(other, op);
  } else if (isString() && other.isString()) {
    return PhProperty(
        op(getValueOr<std::string>(""), other.getValueOr<std::string>("")));
  }
  throw std::runtime_error("Incompatible types for binary operation");
}

int PhProperty::compareValues(const PhProperty &other) const {
  if (_propertyValue.index() != other._propertyValue.index()) {
    return static_cast<int>(_propertyValue.index()) -
           static_cast<int>(other._propertyValue.index());
  }

  if (isNumeric() && other.isNumeric()) {
    double a = getValueOr<double>(0.0);
    double b = other.getValueOr<double>(0.0);
    return (a < b) ? -1 : (a > b) ? 1 : 0;
  }

  // For non-numeric types, just compare indices
  return 0;
}

// Explicit template instantiations
template PhProperty::PhProperty(bool &&);
template PhProperty::PhProperty(int &&);
template PhProperty::PhProperty(int64_t &&);
template PhProperty::PhProperty(float &&);
template PhProperty::PhProperty(double &&);
template PhProperty::PhProperty(std::string &&);
template PhProperty::PhProperty(std::shared_ptr<PhObject> &&);
template PhProperty::PhProperty(std::weak_ptr<PhObject> &&);
template PhProperty::PhProperty(const PhProperty &&);

template PhProperty PhProperty::operator+(int) const;
template PhProperty PhProperty::operator+(float) const;
template PhProperty PhProperty::operator+(double) const;

template PhProperty &PhProperty::operator+=(int);
template PhProperty &PhProperty::operator+=(float);
template PhProperty &PhProperty::operator+=(double);

template bool PhProperty::operator==(bool) const;
template bool PhProperty::operator==(int) const;
template bool PhProperty::operator==(float) const;
template bool PhProperty::operator==(double) const;
template bool PhProperty::operator==(const std::string &) const;

template void PhProperty::setValue(bool &&);
template void PhProperty::setValue(int &&);
template void PhProperty::setValue(int64_t &&);
template void PhProperty::setValue(float &&);
template void PhProperty::setValue(double &&);
template void PhProperty::setValue(std::string &&);
template void PhProperty::setValue(const PhProperty &);
template void PhProperty::setValue(PhProperty &&);
template void PhProperty::setValue(const PhProperty &&);

template bool PhProperty::getValue() const;
template int PhProperty::getValue() const;
template int64_t PhProperty::getValue() const;
template float PhProperty::getValue() const;
template double PhProperty::getValue() const;
template std::string PhProperty::getValue() const;

template bool PhProperty::getValueOr(const bool &) const noexcept;
template int PhProperty::getValueOr(const int &) const noexcept;
template int64_t PhProperty::getValueOr(const int64_t &) const noexcept;
template float PhProperty::getValueOr(const float &) const noexcept;
template double PhProperty::getValueOr(const double &) const noexcept;
template std::string PhProperty::getValueOr(const std::string &) const noexcept;
