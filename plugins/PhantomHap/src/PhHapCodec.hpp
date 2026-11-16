#pragma once

#include <codec/video/PhVideoCodec.hpp>

// The HAP video codec. Reflected, so PhVideoCodecs() finds it while the plugin
// is loaded and the engine adapts it to whichever media backend is active.
//
// Everything here is CPU work -- snappy plus a memcpy of the blocks. Whether
// those blocks are uploaded as they are, resolved through a shader, or
// decompressed is decided by the engine, which is the side that knows the GPU.
class PhHapCodec : public PhVideoCodecInterface {
public:
  const char *name() const override { return "HAP"; }

  bool canDecode(const PhVideoStreamInfo &stream,
                 const PhVideoDecodeOptions &options) const override;

  std::unique_ptr<PhVideoDecodeSession>
  open(const PhVideoStreamInfo &stream,
       const PhVideoDecodeOptions &options) const override;
};
