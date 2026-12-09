#pragma once

#include "core/PhColorSpace.hpp"
#include "core/PhImage.hpp"

#include <cstdint>

// What an output's signal carries: SDR as a canvas has always been sent, or
// HDR on BT.2100's terms -- BT.2020 primaries with PQ or HLG. Chosen per output
// device (PhOutputResource::outputColor), whatever the scenes it shows draw in:
// the compositor encodes every layer for it (an SDR canvas's white lands on
// HDR's reference white, 203 cd/m2, as BT.2408 places graphics), and the
// target configures its surface and its signal's metadata to match.
enum class PhOutputColor : uint8_t {
  Sdr,
  Pq,  // HDR10: BT.2020, SMPTE ST 2084
  Hlg, // BT.2020, ARIB STD-B67
};

// The signal an output of `color` carries.
inline PhColorSpace phOutputColorSpace(PhOutputColor color) {
  switch (color) {
  case PhOutputColor::Pq:
    return {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
  case PhOutputColor::Hlg:
    return {PhColorPrimaries::BT2020, PhColorTransfer::Hlg};
  default:
    return {};
  }
}

// The metadata such a signal declares is PhHdrMetadata (core/PhColorSpace.hpp).
