#include "PhMediaPreviewProvider.hpp"
#include "PhBlockCompression.hpp"
#include "PhImage.hpp"
#include "PhMediaDecoder.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>

std::shared_ptr<PhImage>
PhMediaPreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  return decodePosterFrame(sourcePath);
}

std::shared_ptr<PhImage>
PhMediaPreviewProvider::decodePosterFrame(const std::string &sourcePath) {
  PhMediaDecoder decoder;
  // Take compressed frames as well: a codec the engine can only decode through
  // a block-producing plugin (HAP) would otherwise have no thumbnail on a
  // machine whose system codecs cannot read it -- while playing back fine.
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

  if (frame && phIsBlockCompressed(frame->format())) {
    auto decoded = std::make_shared<PhImage>();
    if (!phDecompressBlockImage(*frame, *decoded))
      return nullptr;
    return decoded;
  }
  return frame;
}
