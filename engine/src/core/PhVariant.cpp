#include "PhVariant.hpp"

/// Converts the property's current value to a string representation.
std::string PhVariant::toString() const {
  return std::visit(
      [](auto &&arg) -> std::string {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return "[Invalid]";
        } else if constexpr (std::is_same_v<T, bool>) {
          return arg ? "true" : "false";
        } else if constexpr (std::is_same_v<T, std::string>) {
          return arg;
        } else if constexpr (std::is_same_v<T, std::shared_ptr<PhObject>>) {
          return arg ? "[Object]" : "[Object:null]";
        } else if constexpr (std::is_same_v<T, std::weak_ptr<PhObject>>) {
          return arg.expired() ? "[Object:expired]" : "[Object]";
        } else {
          return std::to_string(arg);
        }
      },
      _value);
}
