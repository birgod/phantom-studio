#pragma once

#include "PhImage.hpp"
#include <cstddef>
#include <cstdint>

// Public engine-owned ABI for compressed video codecs supplied by modules.
// Backend-specific types deliberately do not cross this boundary: PhEngine
// adapts these POD structures to its private media backend.

enum class PhVideoDecoderResult : uint8_t {
  Success = 0,
  InvalidArgument,
  OpenFailed,
  DecodeFailed,
};

struct PhVideoStreamInfo {
  int streamIndex = 0;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double durationSec = 0.0;
  const char *codecName = nullptr;
  uint32_t codecTag = 0;
  const unsigned char *extraData = nullptr;
  int extraDataSize = 0;
  int timeBaseNumerator = 0;
  int timeBaseDenominator = 0;
};

struct PhVideoDecoderOptions {
  PhPixelFormat preferredFormat = PhPixelFormat::Unknown;
  int acceptCompressedVideo = 0;
};

struct PhEncodedVideoPacket {
  const unsigned char *data = nullptr;
  int size = 0;
  double ptsSec = 0.0;
  double durationSec = 0.0;
  int keyframe = 0;
  int streamIndex = 0;
  int64_t pts = 0;
  int64_t dts = 0;
  int64_t duration = 0;
  int timeBaseNumerator = 0;
  int timeBaseDenominator = 0;
};

inline constexpr int PhVideoDecoderMaxPlanes = 3;

// Custom codecs return CPU-owned planes. owner is private to the codec and is
// handed back unchanged to releaseFrame().
struct PhDecodedVideoFrame {
  int width = 0;
  int height = 0;
  PhPixelFormat format = PhPixelFormat::Unknown;
  double ptsSec = 0.0;
  int planeCount = 0;
  unsigned char *planeData[PhVideoDecoderMaxPlanes]{};
  int planeStride[PhVideoDecoderMaxPlanes]{};
  int planeOffset[PhVideoDecoderMaxPlanes]{};
  unsigned char *data = nullptr;
  int stride = 0;
  int dataSize = 0;
  void *owner = nullptr;
};

struct PhVideoDecoderCodec {
  size_t structSize = sizeof(PhVideoDecoderCodec);
  const char *name = nullptr;
  int (*canDecode)(const PhVideoStreamInfo *stream,
                   const PhVideoDecoderOptions *options) = nullptr;
  PhVideoDecoderResult (*open)(void **outContext,
                               const PhVideoStreamInfo *stream,
                               const PhVideoDecoderOptions *options) = nullptr;
  PhVideoDecoderResult (*decodePacket)(void *context,
                                       const PhEncodedVideoPacket *packet,
                                       PhDecodedVideoFrame *outFrame) = nullptr;
  void (*releaseFrame)(void *context, PhDecodedVideoFrame *frame) = nullptr;
  void (*flush)(void *context) = nullptr;
  void (*close)(void *context) = nullptr;
};
