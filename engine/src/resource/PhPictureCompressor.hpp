#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/image/PhPictureCompression.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

// Has the pictures of models as the GPU takes them (phCompressPicture): there
// one is a quarter of its size, and it is read sooner than the JPEG it is made
// of. Making one takes seconds, so a model read for the first time shows its
// pictures as its file has them; they are compressed meanwhile, one after the
// other and in nobody's way, kept on the disk (PhPictureStore), and there the
// next time it is read.
//
// Off until somebody turns it on: the editor does. An exported project has its
// pictures compressed already, and is not to work on any during a show.
class PH_API PhPictureCompressor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPictureCompressor();
  ~PhPictureCompressor();
  PhPictureCompressor(const PhPictureCompressor &) = delete;
  PhPictureCompressor &operator=(const PhPictureCompressor &) = delete;

  void setEnabled(bool enabled);
  // Whether it is, and the settings (PhGpuSettings) and the GPU have it so.
  bool isEnabled() const;

  // Gives each picture of a model its pixels, or the compressed ones where they
  // were kept; the others with a use are compressed for the next time. For a
  // model read with "encodedPictures". One that cannot be read stays without.
  void prepare(Ph3dDecodeResult &model,
               const std::vector<std::optional<PhPictureUse>> &uses);

  // Until none is left to compress. True when none is.
  bool waitUntilDone(std::chrono::milliseconds timeout);
  // Lets go of those that are left, and of the one it is at.
  void stop();
};
