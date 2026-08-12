#pragma once

#include <PhApi.hpp>

#include <PhImage.hpp>
#include <cstdint>
#include <memory>

// Video is the one codec domain that decodes a packet at a time: the container
// is demuxed by the engine's media backend, which hands the compressed video
// packets back out here. So a codec answers whether it handles a stream and
// opens a session that keeps whatever state the format needs between packets,
// where the other domains decode a whole byte range in one call.
//
// Discovery is the same as everywhere else (PhVideoCodecs() in PhCodecs.hpp):
// a reflected class deriving from PhVideoCodecInterface is found and used, so
// supplying a format is writing that class and linking.
//
// Nothing here mentions the media backend. The engine adapts these types to
// whatever backend is active, which is why a codec never learns which one it
// is decoding for -- or, for compressed output, what the GPU can sample.

inline constexpr int PhVideoMaxPlanes = 3;

// What the container says about a video stream, before any packet is read.
// Pointers are owned by the caller and valid for the duration of the call.
struct PhVideoStreamInfo {
  int streamIndex = 0;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double durationSec = 0.0;
  const char *codecName = nullptr;
  uint32_t codecTag = 0;
  const uint8_t *extraData = nullptr;
  int extraDataSize = 0;
  int timeBaseNumerator = 0;
  int timeBaseDenominator = 0;
};

struct PhVideoDecodeOptions {
  PhPixelFormat preferredFormat = PhPixelFormat::Unknown;
  // The caller can take block-compressed frames as they are. A codec that only
  // has blocks to offer (HAP) declines the stream when this is false, so the
  // backend's own decoder gets it instead of receiving something unusable.
  bool acceptCompressedVideo = false;
};

struct PhEncodedVideoPacket {
  const uint8_t *data = nullptr;
  int size = 0;
  double ptsSec = 0.0;
  double durationSec = 0.0;
  bool keyframe = false;
  int streamIndex = 0;
  int64_t pts = 0;
  int64_t dts = 0;
  int64_t duration = 0;
  int timeBaseNumerator = 0;
  int timeBaseDenominator = 0;
};

// One decoded frame. `storage` owns the pixels and is whatever the codec found
// convenient -- a buffer, a pool lease, a mapped surface. The frame is valid
// for exactly as long as it is held, which is why there is no release call to
// pair with decode(): dropping the frame is the release.
struct PhVideoFrame {
  int width = 0;
  int height = 0;
  PhPixelFormat format = PhPixelFormat::Unknown;
  double ptsSec = 0.0;
  int planeCount = 0;
  const uint8_t *planeData[PhVideoMaxPlanes]{};
  int planeStride[PhVideoMaxPlanes]{};
  int planeOffset[PhVideoMaxPlanes]{};
  int dataSize = 0;
  std::shared_ptr<void> storage;
};

// A decoder bound to one stream. Packets arrive in decode order.
class PH_API PhVideoDecodeSession {
public:
  virtual ~PhVideoDecodeSession() = default;

  virtual bool decode(const PhEncodedVideoPacket &packet,
                      PhVideoFrame &frame) = 0;

  // Drop whatever is buffered, after a seek. Formats whose frames are all
  // keyframes have nothing to do.
  virtual void flush() {}
};

class PH_API PhVideoCodecInterface {
public:
  virtual ~PhVideoCodecInterface() = default;

  virtual const char *name() const = 0;

  virtual bool canDecode(const PhVideoStreamInfo &stream,
                         const PhVideoDecodeOptions &options) const = 0;

  // Null when the stream cannot be opened after all. Codec instances are
  // shared, so everything a stream needs lives in the session.
  virtual std::unique_ptr<PhVideoDecodeSession>
  open(const PhVideoStreamInfo &stream,
       const PhVideoDecodeOptions &options) const = 0;
};
