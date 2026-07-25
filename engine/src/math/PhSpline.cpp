#include "PhSpline.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhSplineInterpolation>("PhSplineInterpolation")
      .module("Phantom.Math")
      .value("Linear", PhSplineInterpolation::Linear)
      .value("Bezier", PhSplineInterpolation::Bezier)
      .value("CatmullRom", PhSplineInterpolation::CatmullRom)
      .value("Monotone", PhSplineInterpolation::Monotone);
}

PH_REGISTRATION {
  PhType<PhSplineKnot2f>("PhSplineKnot2f")
      .module("Phantom.Math")
      .constructor<>()
      .property(
          "position", [](const PhSplineKnot2f &k) { return k.position; },
          [](PhSplineKnot2f &k, const PhVector2f &v) { k.position = v; })
      .property(
          "inTangent", [](const PhSplineKnot2f &k) { return k.inTangent; },
          [](PhSplineKnot2f &k, const PhVector2f &v) { k.inTangent = v; })
      .property(
          "outTangent", [](const PhSplineKnot2f &k) { return k.outTangent; },
          [](PhSplineKnot2f &k, const PhVector2f &v) { k.outTangent = v; });
}

PH_REGISTRATION {
  PhType<PhSplineKnot3f>("PhSplineKnot3f")
      .module("Phantom.Math")
      .constructor<>()
      .property(
          "position", [](const PhSplineKnot3f &k) { return k.position; },
          [](PhSplineKnot3f &k, const PhVector3f &v) { k.position = v; })
      .property(
          "inTangent", [](const PhSplineKnot3f &k) { return k.inTangent; },
          [](PhSplineKnot3f &k, const PhVector3f &v) { k.inTangent = v; })
      .property(
          "outTangent", [](const PhSplineKnot3f &k) { return k.outTangent; },
          [](PhSplineKnot3f &k, const PhVector3f &v) { k.outTangent = v; });
}

PH_REGISTRATION {
  PhType<PhSpline2f>("PhSpline2f")
      .module("Phantom.Math")
      .constructor<>()
      .property(
          "interpolation",
          [](const PhSpline2f &s) {
            return static_cast<int>(s.interpolation());
          },
          [](PhSpline2f &s, int v) {
            s.setInterpolation(static_cast<PhSplineInterpolation>(v));
          })
      .property_meta(PhMeta::Enum, "PhSplineInterpolation")
      .property(
          "closed", [](const PhSpline2f &s) { return s.closed(); },
          [](PhSpline2f &s, bool v) { s.setClosed(v); })
      .property("knots", &PhSpline2f::getKnots, &PhSpline2f::setKnots);
}

PH_REGISTRATION {
  PhType<PhSpline3f>("PhSpline3f")
      .module("Phantom.Math")
      .constructor<>()
      .property(
          "interpolation",
          [](const PhSpline3f &s) {
            return static_cast<int>(s.interpolation());
          },
          [](PhSpline3f &s, int v) {
            s.setInterpolation(static_cast<PhSplineInterpolation>(v));
          })
      .property_meta(PhMeta::Enum, "PhSplineInterpolation")
      .property(
          "closed", [](const PhSpline3f &s) { return s.closed(); },
          [](PhSpline3f &s, bool v) { s.setClosed(v); })
      .property("knots", &PhSpline3f::getKnots, &PhSpline3f::setKnots);
}
