#include "math/PhRect.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRectf>("Rectf")
      .module("Math")
      .constructor<>()
      .constructor<float, float, float, float>()
      .params({"x", "y", "width", "height"})
      .property("position", &PhRectf::position)
      .property("size", &PhRectf::size)
      .method("center", &PhRectf::center)
      .method("area", &PhRectf::area)
      .method("isEmpty", &PhRectf::isEmpty);
}

PH_REGISTRATION {
  PhType<PhRecti>("Recti")
      .module("Math")
      .constructor<>()
      .constructor<int, int, int, int>()
      .property("position", &PhRecti::position)
      .property("size", &PhRecti::size);
}
