#include "PhOutputLayout.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhOutputLayout>("OutputLayout")
      .module("Output")
      .constructor<>()
      .property("cropX", &PhOutputLayout::cropX)
      .property("cropY", &PhOutputLayout::cropY)
      .property("cropW", &PhOutputLayout::cropW)
      .property("cropH", &PhOutputLayout::cropH)
      .property("dstX", &PhOutputLayout::dstX)
      .property("dstY", &PhOutputLayout::dstY)
      .property("dstW", &PhOutputLayout::dstW)
      .property("dstH", &PhOutputLayout::dstH)
      .property("blend", &PhOutputLayout::blend);
}
