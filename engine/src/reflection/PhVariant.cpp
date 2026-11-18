#include "reflection/PhVariant.hpp"

#include <charconv>
#if defined(__APPLE__)
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>

#include <xlocale.h>
#endif

// What every visit over the whole set of alternatives costs to compile -- up to
// 16 x 16 instantiations for the arithmetic -- is paid here once, not in each
// of the hundreds of files that hold a PhVariant.

const std::type_info &PhVariant::getTypeInfo() const {
  return std::visit(
      [](auto &&arg) -> const std::type_info & {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, PhSharedPtrHolder> ||
                      std::is_same_v<T, PhRawPtrHolder>) {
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

std::type_index PhVariant::getTypeIndex() const {
  return std::type_index(getTypeInfo());
}

bool PhVariant::toBool() const { return getValue<bool>(); }

int8_t PhVariant::toInt8() const { return getValue<int8_t>(); }

int16_t PhVariant::toInt16() const { return getValue<int16_t>(); }

int32_t PhVariant::toInt32() const { return getValue<int32_t>(); }

int64_t PhVariant::toInt64() const { return getValue<int64_t>(); }

uint8_t PhVariant::toUInt8() const { return getValue<uint8_t>(); }

uint16_t PhVariant::toUInt16() const { return getValue<uint16_t>(); }

uint32_t PhVariant::toUInt32() const { return getValue<uint32_t>(); }

uint64_t PhVariant::toUInt64() const { return getValue<uint64_t>(); }

float PhVariant::toFloat() const { return getValue<float>(); }

double PhVariant::toDouble() const { return getValue<double>(); }

int64_t PhVariant::toInteger() const {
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
          auto res = std::from_chars(arg.data(), last, result);
          return res.ec == std::errc() ? result : 0;
        }
        return 0;
      },
      _value);
}

double PhVariant::toReal() const {
  if (!isValid() || isNull()) {
    return 0.0;
  }
  return std::visit(
      [](auto &&arg) -> double {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
          return static_cast<double>(arg);
        } else if constexpr (std::is_same_v<T, std::string>) {
#if defined(__APPLE__)
          // ⚠️ libc++ on macOS reads floating point with from_chars only from
          // macOS 26 on, and the application runs on older. strtod reads the
          // same once kept from what from_chars refuses -- whitespace or a
          // plus sign in front, hexadecimal -- and from the user's locale,
          // which may have a comma for the point.
          if (arg.empty() || arg.front() == '+' ||
              std::isspace(static_cast<unsigned char>(arg.front())))
            return 0.0;
          const size_t sign = arg.front() == '-' ? 1 : 0;
          if (arg.size() > sign + 1 && arg[sign] == '0' &&
              (arg[sign + 1] == 'x' || arg[sign + 1] == 'X'))
            return 0.0;
          errno = 0;
          const double result = strtod_l(arg.c_str(), nullptr, nullptr);
          // Out of range is an error to from_chars.
          if (errno == ERANGE && (std::isinf(result) || result == 0.0))
            return 0.0;
          return result;
#else
          double result = 0.0;
          const auto [last, error] =
              std::from_chars(arg.data(), arg.data() + arg.size(), result);
          return error == std::errc() ? result : 0.0;
#endif
        }
        return 0.0;
      },
      _value);
}

std::string PhVariant::toString() const {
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
        } else if constexpr (std::is_same_v<T, PhSharedPtrHolder>) {
          return arg.ptr ? std::format("[object @ {}]", arg.ptr.get())
                         : "[null]";
        } else if constexpr (std::is_same_v<T, PhRawPtrHolder>) {
          return arg.ptr ? std::format("[raw ref @ {}]", arg.ptr) : "[null]";
        } else {
          return std::to_string(arg);
        }
      },
      _value);
}

bool PhVariant::canConvertTo(const std::type_info &type) const {
  if (!isValid())
    return false;
  if (type == typeid(PhVariant))
    return true;
  if (getTypeInfo() == type)
    return true;

  const bool targetNumeric =
      type == typeid(int8_t) || type == typeid(int16_t) ||
      type == typeid(int32_t) || type == typeid(int64_t) ||
      type == typeid(uint8_t) || type == typeid(uint16_t) ||
      type == typeid(uint32_t) || type == typeid(uint64_t) ||
      type == typeid(size_t) || type == typeid(float) || type == typeid(double);
  if (!targetNumeric)
    return false;

  switch (getValueType()) {
  case ValueType::INT8:
  case ValueType::INT16:
  case ValueType::INT32:
  case ValueType::INT64:
  case ValueType::UINT8:
  case ValueType::UINT16:
  case ValueType::UINT32:
  case ValueType::UINT64:
  case ValueType::FLOAT:
  case ValueType::DOUBLE:
    return true;
  default:
    return false;
  }
}

PhVariant &PhVariant::operator+=(const PhVariant &other) {
  return *this = *this + other;
}

PhVariant &PhVariant::operator-=(const PhVariant &other) {
  return *this = *this - other;
}

PhVariant &PhVariant::operator*=(const PhVariant &other) {
  return *this = *this * other;
}

PhVariant &PhVariant::operator/=(const PhVariant &other) {
  return *this = *this / other;
}

PhVariant &PhVariant::operator++() { return *this += 1; }

PhVariant PhVariant::operator++(int) {
  PhVariant temp = *this;
  ++(*this);
  return temp;
}

PhVariant &PhVariant::operator--() { return *this -= 1; }

PhVariant PhVariant::operator--(int) {
  PhVariant temp = *this;
  --(*this);
  return temp;
}

std::partial_ordering operator<=>(const PhVariant &lhs, const PhVariant &rhs) {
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

bool operator==(const PhVariant &lhs, const PhVariant &rhs) {
  return (lhs <=> rhs) == 0;
}

PhVariant operator+(const PhVariant &lhs, const PhVariant &rhs) {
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

PhVariant operator-(const PhVariant &lhs, const PhVariant &rhs) {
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

PhVariant operator*(const PhVariant &lhs, const PhVariant &rhs) {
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

PhVariant operator/(const PhVariant &lhs, const PhVariant &rhs) {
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

std::ostream &operator<<(std::ostream &os, const PhVariant &prop) {
  os << prop.toString();
  return os;
}
