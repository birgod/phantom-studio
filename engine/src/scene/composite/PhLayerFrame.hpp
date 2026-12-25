#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <string>

// What an editor draws around a layer and has its handles on, where that is not
// the rectangle of the layer (PhLayerComponent::shownFrame). What is in it is
// larger or smaller by the size of the layer, but stays where it is then.
struct PH_API PhLayerFrame {
  PhRectf rect;
  // The id of the layer that has to be moved or turned for it to go along,
  // where that is not the layer it is of.
  std::string carrierId;
};