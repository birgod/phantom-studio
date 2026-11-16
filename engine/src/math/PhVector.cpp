#include "math/PhVector.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhVector2f>("Vector2f")
      .module("Math")
      .constructor<>()
      .constructor<float, float>()
      .params({"x", "y"})
      .property(
          "x", [](const PhVector2f &v) { return v.x(); },
          [](PhVector2f &v, float val) { v.x() = val; })
      .property(
          "y", [](const PhVector2f &v) { return v.y(); },
          [](PhVector2f &v, float val) { v.y() = val; })
      .method("dot", &PhVector2f::dot)
      .method("length", &PhVector2f::length)
      .method("lengthSquared", &PhVector2f::lengthSquared)
      .method("normalized", &PhVector2f::normalized)
      .method("normalize", &PhVector2f::normalize)
      .method("distance", &PhVector2f::distance)
      .method("lerp", &PhVector2f::lerp);
}

PH_REGISTRATION {
  PhType<PhVector3f>("Vector3f")
      .module("Math")
      .constructor<>()
      .constructor<float, float, float>()
      .params({"x", "y", "z"})
      .property(
          "x", [](const PhVector3f &v) { return v.x(); },
          [](PhVector3f &v, float val) { v.x() = val; })
      .property(
          "y", [](const PhVector3f &v) { return v.y(); },
          [](PhVector3f &v, float val) { v.y() = val; })
      .property(
          "z", [](const PhVector3f &v) { return v.z(); },
          [](PhVector3f &v, float val) { v.z() = val; })
      .method("dot", &PhVector3f::dot)
      .method("cross", &PhVector3f::cross)
      .method("length", &PhVector3f::length)
      .method("lengthSquared", &PhVector3f::lengthSquared)
      .method("normalized", &PhVector3f::normalized)
      .method("normalize", &PhVector3f::normalize)
      .method("distance", &PhVector3f::distance)
      .method("lerp", &PhVector3f::lerp);
}

PH_REGISTRATION {
  PhType<PhVector4f>("Vector4f")
      .module("Math")
      .constructor<>()
      .constructor<float, float, float, float>()
      .params({"x", "y", "z", "w"})
      .property(
          "x", [](const PhVector4f &v) { return v.x(); },
          [](PhVector4f &v, float val) { v.x() = val; })
      .property(
          "y", [](const PhVector4f &v) { return v.y(); },
          [](PhVector4f &v, float val) { v.y() = val; })
      .property(
          "z", [](const PhVector4f &v) { return v.z(); },
          [](PhVector4f &v, float val) { v.z() = val; })
      .property(
          "w", [](const PhVector4f &v) { return v.w(); },
          [](PhVector4f &v, float val) { v.w() = val; })
      .method("dot", &PhVector4f::dot)
      .method("length", &PhVector4f::length)
      .method("lengthSquared", &PhVector4f::lengthSquared)
      .method("normalized", &PhVector4f::normalized)
      .method("normalize", &PhVector4f::normalize)
      .method("lerp", &PhVector4f::lerp);
}

// Integer vectors carry only data (used e.g. for grid sizes), so they expose
// their components but none of the floating-point geometry methods.
PH_REGISTRATION {
  PhType<PhVector2i>("Vector2i")
      .module("Math")
      .constructor<>()
      .constructor<int, int>()
      .property(
          "x", [](const PhVector2i &v) { return v.x(); },
          [](PhVector2i &v, int val) { v.x() = val; })
      .property(
          "y", [](const PhVector2i &v) { return v.y(); },
          [](PhVector2i &v, int val) { v.y() = val; });
}

PH_REGISTRATION {
  PhType<PhVector3i>("Vector3i")
      .module("Math")
      .constructor<>()
      .constructor<int, int, int>()
      .property(
          "x", [](const PhVector3i &v) { return v.x(); },
          [](PhVector3i &v, int val) { v.x() = val; })
      .property(
          "y", [](const PhVector3i &v) { return v.y(); },
          [](PhVector3i &v, int val) { v.y() = val; })
      .property(
          "z", [](const PhVector3i &v) { return v.z(); },
          [](PhVector3i &v, int val) { v.z() = val; });
}

PH_REGISTRATION {
  PhType<PhVector4i>("Vector4i")
      .module("Math")
      .constructor<>()
      .constructor<int, int, int, int>()
      .property(
          "x", [](const PhVector4i &v) { return v.x(); },
          [](PhVector4i &v, int val) { v.x() = val; })
      .property(
          "y", [](const PhVector4i &v) { return v.y(); },
          [](PhVector4i &v, int val) { v.y() = val; })
      .property(
          "z", [](const PhVector4i &v) { return v.z(); },
          [](PhVector4i &v, int val) { v.z() = val; })
      .property(
          "w", [](const PhVector4i &v) { return v.w(); },
          [](PhVector4i &v, int val) { v.w() = val; });
}
