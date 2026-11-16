#include "math/PhAABB.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAABB>("AABB")
      .module("Math")
      .constructor<>()
      // Setting a corner makes it a box: a caller naming min and max should
      // not also have to say the box exists.
      .property(
          "min", [](const PhAABB &box) { return box.min; },
          [](PhAABB &box, const PhVector3f &v) {
            box.min = v;
            box.valid = true;
          })
      .property(
          "max", [](const PhAABB &box) { return box.max; },
          [](PhAABB &box, const PhVector3f &v) {
            box.max = v;
            box.valid = true;
          })
      .property("valid", &PhAABB::valid)
      .readonly_property("center",
                         [](const PhAABB &box) {
                           return PhVector3f((box.min + box.max) * 0.5f);
                         })
      .readonly_property("size", [](const PhAABB &box) {
        return PhVector3f(box.max - box.min);
      });
}
