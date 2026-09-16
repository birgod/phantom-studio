#include "PhAABB.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAABB>("AABB")
      .module("Math")
      .constructor<>()
      .property("min", &PhAABB::min)
      .property("max", &PhAABB::max)
      .property("valid", &PhAABB::valid)
      .readonly_property("center",
                         [](const PhAABB &box) {
                           return PhVector3f((box.min + box.max) * 0.5f);
                         })
      .readonly_property("size", [](const PhAABB &box) {
        return PhVector3f(box.max - box.min);
      });
}
