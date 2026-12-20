#include "math/PhMatrix.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMatrix2f>("Matrix2f")
      .module("Math")
      .constructor<>()
      .readonly_property("rows", &PhMatrix2f::rows)
      .readonly_property("cols", &PhMatrix2f::cols)
      .method("at", &PhMatrix2f::at)
      .params({"row", "col"})
      .method("setAt", &PhMatrix2f::setAt)
      .params({"row", "col", "value"})
      .method("transpose", &PhMatrix2f::transpose)
      .method("inverse", &PhMatrix2f::inverse)
      .method("determinant", &PhMatrix2f::determinant)
      .method("trace", &PhMatrix2f::trace)
      .method("norm", &PhMatrix2f::norm);
}

PH_REGISTRATION {
  PhType<PhMatrix3f>("Matrix3f")
      .module("Math")
      .constructor<>()
      .readonly_property("rows", &PhMatrix3f::rows)
      .readonly_property("cols", &PhMatrix3f::cols)
      .method("at", &PhMatrix3f::at)
      .params({"row", "col"})
      .method("setAt", &PhMatrix3f::setAt)
      .params({"row", "col", "value"})
      .method("transpose", &PhMatrix3f::transpose)
      .method("inverse", &PhMatrix3f::inverse)
      .method("determinant", &PhMatrix3f::determinant)
      .method("trace", &PhMatrix3f::trace)
      .method("norm", &PhMatrix3f::norm);
}

PH_REGISTRATION {
  PhType<PhMatrix4f>("Matrix4f")
      .module("Math")
      .constructor<>()
      .readonly_property("rows", &PhMatrix4f::rows)
      .readonly_property("cols", &PhMatrix4f::cols)
      .method("at", &PhMatrix4f::at)
      .params({"row", "col"})
      .method("setAt", &PhMatrix4f::setAt)
      .params({"row", "col", "value"})
      .method("transpose", &PhMatrix4f::transpose)
      .method("inverse", &PhMatrix4f::inverse)
      .method("determinant", &PhMatrix4f::determinant)
      .method("trace", &PhMatrix4f::trace)
      .method("norm", &PhMatrix4f::norm);
}
