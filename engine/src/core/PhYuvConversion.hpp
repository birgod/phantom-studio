#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// CPU conversion of the YUV formats (phIsYuvFormat) to RGBA8, for consumers
// that read pixels -- a thumbnail, a graph node -- rather than sample a
// texture. The texture path converts on the GPU instead (PhYuvResolver), with
// the same matrix and range: the ones the image carries in yuvEncoding(). A
// picture whose colorSpace() is not SDR BT.709 comes out as the GPU resolve
// writes it to an RGBA8 target: SDR on BT.709, an HDR one, or one with a
// lightCurve(), toned down.
PH_API bool phConvertYuvImage(const PhImage &source, PhImage &destination);

// The matrix of a picture whose signal does not name one: BT.601 for
// standard definition, BT.709 above it. What decoders and cards assume;
// BT.2020 is never guessed, only signalled.
PH_API PhYuvMatrix phGuessYuvMatrix(int width, int height);

// Rows of packed pixels as a video card hands them over or takes them, so a
// capture or output plugin needs no converter of its own. SIMD where the CPU
// has it: every frame of a UHD signal goes through these.
//
// Byte orders are as they lie in memory. BGRA is PhPixelFormat::BGRA8:
// B, G, R, A. UYVY is 8-bit 4:2:2, Cb Y0 Cr Y1 for each two pixels:
// DeckLink's 8BitYUV, AJA's 8-bit YCbCr. ARGB is A, R, G, B: DeckLink's
// 8BitARGB.
//
// The YUV ones take the signal's matrix and range, with the same
// coefficients as the GPU resolve (PhYuvResolver). Going to UYVY, the two
// pixels of a pair share the average of their chroma; an odd width's last
// pair repeats its one pixel.
//
// Strides are in bytes and may pad a row. False, with nothing written, when
// an argument cannot describe a picture (null, empty, a stride too short).
PH_API bool phConvertUyvyToBgra(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height,
                                const PhYuvEncoding &encoding);
PH_API bool phConvertBgraToUyvy(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height,
                                const PhYuvEncoding &encoding);
// v210, 10-bit 4:2:2: AJA's 10-bit YCbCr, DeckLink's 10BitYUV. Six pixels to
// four little-endian 32-bit words of three samples each (bits 0-9, 10-19,
// 20-29), in UYVY's order: Cb0 Y0 Cr0 | Y1 Cb1 Y2 | Cr1 Y3 Cb2 | Y4 Cr2 Y5.
// The samples are worked out to ten bits, not eight shifted up. A row is
// whole groups of six; pixels past the picture in its last group are black.
PH_API bool phConvertBgraToV210(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height,
                                const PhYuvEncoding &encoding);
// The same v210 from ten bits a channel: PhGpuTextureFormat::RGB10A2 as it
// downloads, a little-endian word a pixel with R in bits 0-9, G in 10-19 and B
// in 20-29 (alpha is not carried). What an HDR output sends: its signal needs
// all ten bits, which BGRA cannot give it. Samples stay off SDI's reserved
// codes (0-3, 1020-1023).
PH_API bool phConvertRgb10a2ToV210(const uint8_t *source, int sourceStride,
                                   uint8_t *destination, int destinationStride,
                                   int width, int height,
                                   const PhYuvEncoding &encoding);
// P010, 10-bit 4:2:0, from the same RGB10A2: what an HDR stream's encoder
// (HEVC Main 10) takes. A plane of 16-bit little-endian luma samples, then one
// of interleaved Cb Cr at half size each way, each sample's ten bits at the
// top. A chroma sample is the average of its 2x2 block; an odd width or height
// repeats the last column or row into it.
PH_API bool phConvertRgb10a2ToP010(const uint8_t *source, int sourceStride,
                                   uint8_t *luma, int lumaStride,
                                   uint8_t *chroma, int chromaStride, int width,
                                   int height, const PhYuvEncoding &encoding);
PH_API bool phConvertArgbToBgra(const uint8_t *source, int sourceStride,
                                uint8_t *destination, int destinationStride,
                                int width, int height);
