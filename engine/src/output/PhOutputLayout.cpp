#include "PhOutputLayout.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhLayerSignal>("LayerSignal")
      .module("Output")
      .value("Picture", PhLayerSignal::Picture)
      .value("Fill", PhLayerSignal::Fill)
      .value("UnshapedFill", PhLayerSignal::UnshapedFill)
      .value("Key", PhLayerSignal::Key);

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
