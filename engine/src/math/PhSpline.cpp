#include "math/PhSpline.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhSplineInterpolation>("SplineInterpolation")
      .module("Math")
      .value("Linear", PhSplineInterpolation::Linear)
      .value("Bezier", PhSplineInterpolation::Bezier)
      .value("CatmullRom", PhSplineInterpolation::CatmullRom)
      .value("Monotone", PhSplineInterpolation::Monotone);
}

PH_REGISTRATION {
  PhType<PhSplineKnot2f>("SplineKnot2f")
      .module("Math")
      .constructor<>()
      .property("position", &PhSplineKnot2f::position)
      .property("inTangent", &PhSplineKnot2f::inTangent)
      .property("outTangent", &PhSplineKnot2f::outTangent);
}

PH_REGISTRATION {
  PhType<PhSplineKnot3f>("SplineKnot3f")
      .module("Math")
      .constructor<>()
      .property("position", &PhSplineKnot3f::position)
      .property("inTangent", &PhSplineKnot3f::inTangent)
      .property("outTangent", &PhSplineKnot3f::outTangent);
}

PH_REGISTRATION {
  PhType<PhSpline2f>("Spline2f")
      .module("Math")
      .constructor<>()
      .property("interpolation", &PhSpline2f::interpolation,
                &PhSpline2f::setInterpolation)
      .meta(PhMeta::Enum, "SplineInterpolation")
      .property("closed", &PhSpline2f::closed, &PhSpline2f::setClosed)
      .property("knots", &PhSpline2f::knots, &PhSpline2f::setKnots);
}

PH_REGISTRATION {
  PhType<PhSpline3f>("Spline3f")
      .module("Math")
      .constructor<>()
      .property("interpolation", &PhSpline3f::interpolation,
                &PhSpline3f::setInterpolation)
      .meta(PhMeta::Enum, "SplineInterpolation")
      .property("closed", &PhSpline3f::closed, &PhSpline3f::setClosed)
      .property("knots", &PhSpline3f::knots, &PhSpline3f::setKnots);
}
