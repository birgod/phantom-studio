#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// CPU conversion of the YUV formats (phIsYuvFormat) to RGBA8, for consumers
// that read pixels -- a thumbnail, a graph node -- rather than sample a
// texture. The texture path converts on the GPU instead (PhYuvResolver), with
// the same matrix and range: the ones the image carries in yuvEncoding().
PH_API bool phConvertYuvImage(const PhImage &source, PhImage &destination);

// Rows of packed pixels as a video card hands them over or takes them, so a
// capture or output plugin needs no converter of its own. SIMD where the CPU
// has it: every frame of a UHD signal goes through these.
//
// Byte orders are as they lie in memory. BGRA is PhPixelFormat::BGRA8:
// B, G, R, A. UYVY is 8-bit 4:2:2, Cb Y0 Cr Y1 for each two pixels:
// DeckLink's 8BitYUV, AJA's 8-bit YCbCr. ARGB is A, R, G, B: DeckLink's
// 8BitARGB. The YUV ones use BT.601 at video range -- what both plugins have
// always used, whatever the signal says.
//
// Strides are in bytes and may pad a row. False, with nothing written, when
// an argument cannot describe a picture (null, empty, a stride too short).
PH_API bool phConvertUyvyToBgra(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height);
PH_API bool phConvertBgraToUyvy(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height);
PH_API bool phConvertArgbToBgra(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height);
