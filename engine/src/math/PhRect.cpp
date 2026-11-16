#include "math/PhRect.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRectf>("Rectf")
      .module("Math")
      .constructor<>()
      .constructor<float, float, float, float>()
      .params({"x", "y", "width", "height"})
      .property(
          "position", [](const PhRectf &r) { return r.position; },
          [](PhRectf &r, const PhVector2f &v) { r.position = v; })
      .property(
          "size", [](const PhRectf &r) { return r.size; },
          [](PhRectf &r, const PhVector2f &v) { r.size = v; })
      .method("center", &PhRectf::center)
      .method("area", &PhRectf::area)
      .method("isEmpty", &PhRectf::isEmpty);
}

PH_REGISTRATION {
  PhType<PhRecti>("Recti")
      .module("Math")
      .constructor<>()
      .constructor<int, int, int, int>()
      .property(
          "position", [](const PhRecti &r) { return r.position; },
          [](PhRecti &r, const PhVector2i &v) { r.position = v; })
      .property(
          "size", [](const PhRecti &r) { return r.size; },
          [](PhRecti &r, const PhVector2i &v) { r.size = v; });
}
