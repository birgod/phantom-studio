#include "math/PhQuaternion.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhQuaternionf>("Quaternionf")
      .module("Math")
      .constructor<>()
      .constructor<float, float, float, float>()
      // The order the constructor takes them in, which is Eigen's: the real
      // part first. Naming them x, y, z, w read as the order everything else
      // uses and quietly built a different rotation.
      .params({"w", "x", "y", "z"})
      .property(
          "w", [](const PhQuaternionf &q) { return q.w(); },
          [](PhQuaternionf &q, float val) { q.w() = val; })
      .property(
          "x", [](const PhQuaternionf &q) { return q.x(); },
          [](PhQuaternionf &q, float val) { q.x() = val; })
      .property(
          "y", [](const PhQuaternionf &q) { return q.y(); },
          [](PhQuaternionf &q, float val) { q.y() = val; })
      .property(
          "z", [](const PhQuaternionf &q) { return q.z(); },
          [](PhQuaternionf &q, float val) { q.z() = val; })
      .method("conjugate", &PhQuaternionf::conjugate)
      .method("inverse", &PhQuaternionf::inverse)
      .method("norm", &PhQuaternionf::norm)
      .method("normalized", &PhQuaternionf::normalized)
      .method("normalize", &PhQuaternionf::normalize)
      .method("slerp", &PhQuaternionf::slerp)
      .method("toEuler", &PhQuaternionf::toEuler)
      .method("rotate", &PhQuaternionf::rotate);
}
