#include "output/PhOutputLayout.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhOutputSignal>("OutputSignal")
      .module("Output")
      .value("Picture", PhOutputSignal::Picture)
      .value("Fill", PhOutputSignal::Fill)
      .value("UnshapedFill", PhOutputSignal::UnshapedFill)
      .value("Key", PhOutputSignal::Key);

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
      .property("blend", &PhOutputLayout::blend)
      .property("signal", &PhOutputLayout::signal);
}
