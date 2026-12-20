#include "math/PhMath.hpp"

#include "reflection/PhReflection.hpp"

// Math constants and free functions had no way into reflection before modules:
// they belong to no class, so scripting and the editor could not see them.
PH_REGISTRATION {
  PhModule("Math")
      .module_meta(PhMeta::Description, "Math constants and scalar helpers")
      .constant("PI", PH_PI_D)
      .constant("TAU", PH_TAU_D)
      .constant("HALF_PI", PH_HALF_PI_D)
      .constant("QUARTER_PI", PH_QUARTER_PI_D)
      .constant("EPSILON", PH_EPSILON_D)
      .function("deg2rad", &deg2rad<double>)
      .params({"degrees"})
      .function("rad2deg", &rad2deg<double>)
      .params({"radians"})
      .function(
          "fuzzyEqual", +[](double a, double b) { return fuzzyEqual(a, b); })
      .params({"a", "b"});
}
