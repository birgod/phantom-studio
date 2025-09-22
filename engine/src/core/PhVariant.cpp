#include "PhVariant.hpp"
#include "PhClass.hpp"

/// Converts the property's current value to a string representation.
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
        } else if constexpr (std::is_same_v<T, std::shared_ptr<PhClass>>) {
          if (!arg) {
            return "[null]";
          }
          return "[" + std::string(arg->getClassName()) + "]";
        } else if constexpr (std::is_same_v<T, std::weak_ptr<PhClass>>) {
          if (arg.expired()) {
            return "[expired]";
          }
          if (auto locked = arg.lock()) {
            return "[" + std::string(locked->getClassName()) + "]";
          }
          return "[null]";
        } else {
          return std::to_string(arg);
        }
      },
      _value);
}
