#pragma once

#include <cstdint>

// What a scene draws its pictures in.
//   Sdr  an SDR picture, 2.2-encoded, in RGBA8 -- what the engine has always
//        drawn. An HDR source is toned down to fit as it is drawn.
//   Hdr  linear light (BT.709 primaries, 1.0 reference white; PhColorSpace) in
//        RGBA16F: an HDR source keeps its highlights, and layers blend as light
//        does. Each output turns it into what its signal carries.
enum class PhSceneColorMode : uint8_t { Sdr, Hdr };
