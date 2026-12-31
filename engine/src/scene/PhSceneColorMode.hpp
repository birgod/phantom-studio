#pragma once

#include <cstdint>

// What a scene draws its pictures in.
//   Sdr  an SDR picture, 2.2-encoded, in 16 bits a channel (RGBA16): what lies
//        between the steps of 8 bits is kept until an output shows it, which
//        dithers. An HDR source is toned down to fit as it is drawn.
//   Hdr  linear light (BT.709 primaries, 1.0 reference white; PhColorSpace) in
//        RGBA16F: an HDR source keeps its highlights, and layers blend as light
//        does. Each output turns it into what its signal carries.
//   Sdr8 as Sdr, in 8 bits: half the memory and a little faster, but slow
//        gradients that fade out can show steps.
enum class PhSceneColorMode : uint8_t { Sdr, Hdr, Sdr8 };
