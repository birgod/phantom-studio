#include "math/PhMatrix.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMatrix2f>("Matrix2f")
      .module("Math")
      .constructor<>()
      .readonly_property("rows", [](const PhMatrix2f &m) { return m.rows(); })
      .readonly_property("cols", [](const PhMatrix2f &m) { return m.cols(); })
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
      .readonly_property("rows", [](const PhMatrix3f &m) { return m.rows(); })
      .readonly_property("cols", [](const PhMatrix3f &m) { return m.cols(); })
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
      .readonly_property("rows", [](const PhMatrix4f &m) { return m.rows(); })
      .readonly_property("cols", [](const PhMatrix4f &m) { return m.cols(); })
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
