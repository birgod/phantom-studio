#include "device/stillcamera/PhStillCamera.hpp"

#include "reflection/PhReflection.hpp"

#include <cmath>
#include <cstdlib>
#include <format>

std::string phStillStopsText(double stops) {
  // Sixths hold both a third and a half; the nearest wins, whatever the body
  // rounded (-4.6 for -4 2/3).
  const int sixths = static_cast<int>(std::lround(std::abs(stops) * 6.0));
  if (sixths == 0)
    return "0";
  const char sign = stops < 0 ? '-' : '+';
  const int whole = sixths / 6;
  const int rest = sixths % 6;
  const char *fraction = rest == 1 || rest == 2   ? "1/3"
                         : rest == 3              ? "1/2"
                         : rest == 4 || rest == 5 ? "2/3"
                                                  : "";
  if (!*fraction)
    return std::format("{}{}", sign, whole);
  if (whole == 0)
    return std::format("{}{}", sign, fraction);
  return std::format("{}{} {}", sign, whole, fraction);
}

PH_REGISTRATION {
  PhType<PhStillCameraControl>("StillCameraControl")
      .module("Resource")
      .constructor<>()
      .property("name", &PhStillCameraControl::name)
      .property("label", &PhStillCameraControl::label)
      .property("value", &PhStillCameraControl::value)
      .property("choices", &PhStillCameraControl::choices)
      .property("readOnly", &PhStillCameraControl::readOnly);
}
