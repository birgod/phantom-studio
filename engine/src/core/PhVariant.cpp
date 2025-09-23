#include "PhVariant.hpp"
#include <sstream>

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
        } else {
          return std::to_string(arg);
        }
      },
      _value);
}
