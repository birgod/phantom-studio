#include "reflection/PhTypeTraits.hpp"

namespace PhTypeTraits {

// Out of line so that name() runs in the engine, whose list of names lives as
// long as any type_info that points into it (see the header).
std::string nameOf(const std::type_info &type) {
  static const std::string spelled = demangle(typeid(std::string).name());
  constexpr std::string_view word = "string";
  std::string name = demangle(type.name());
  for (size_t at = name.find(spelled); at != std::string::npos;
       at = name.find(spelled, at)) {
    // MSVC keeps the class key on a name inside another: "class std::...".
    constexpr std::string_view key = "class ";
    size_t from = at;
    if (at >= key.size() && name.compare(at - key.size(), key.size(), key) == 0)
      from -= key.size();
    name.replace(from, at - from + spelled.size(), word);
    at = from + word.size();
  }
  return name;
}

} // namespace PhTypeTraits
