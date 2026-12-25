#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

// What an editor draws around a layer and has its handles on, where that is not
// the rectangle of the layer (PhLayerComponent::shownFrame). What is in it is
// larger or smaller by the size of the layer, but stays where it is then.
struct PH_API PhLayerFrame {
  PhRectf rect;
  // Whether it goes along when the layer is moved or turned.
  bool isCarried = true;
};