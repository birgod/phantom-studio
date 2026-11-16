#include "asset/preview/PhMediaPreviewProvider.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "media/PhMediaDecoder.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/media/PhMovieResource.hpp"

#include <algorithm>

std::shared_ptr<PhImage>
PhMediaPreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  return decodePosterFrame(sourcePath);
}

std::shared_ptr<PhImage>
PhMediaPreviewProvider::decodePosterFrame(const std::string &sourcePath) {
  PhMediaDecoder decoder;
  // Take GPU-ready frames as well: a codec the engine can only decode through
  // a block-producing plugin (HAP) would otherwise have no thumbnail on a
  // machine whose system codecs cannot read it -- while playing back fine.
  // Expanded below, like any frame meant for the GPU.
  decoder.setAcceptCompressedVideo(true);
  if (!decoder.open(sourcePath, true, false))
    return nullptr;
  if (!decoder.info().hasVideo)
    return nullptr;
  // A frame slightly in avoids black lead-in frames; fall back to the start.
  const double duration = decoder.info().duration;
  if (duration > 0.0)
    decoder.seek(std::min(1.0, duration * 0.1));
  auto frame = decoder.readVideoFrame();
  if (!frame) {
    decoder.seek(0.0);
    frame = decoder.readVideoFrame();
  }

  if (frame && PhImageOps::needsExpansion(frame->format()))
    return PhImageOps::convert(*frame, PhPixelFormat::RGBA8);
  return frame;
}
