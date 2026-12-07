#include "reflection/PhTypeTraits.hpp"

namespace PhTypeTraits {

// Out of line so that name() runs in the engine, whose list of names lives as
// long as any type_info that points into it (see the header).
std::string nameOf(const std::type_info &type) { return demangle(type.name()); }

} // namespace PhTypeTraits
