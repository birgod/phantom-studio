#include "PhMediaThumbnailProvider.hpp"
#include "PhImage.hpp"
#include "PhMediaDecoder.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>

bool PhMediaThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhMediaSourceResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhMediaThumbnailProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  return decodePosterFrame(sourcePath);
}

std::shared_ptr<PhImage>
PhMediaThumbnailProvider::decodePosterFrame(const std::string &sourcePath) {
  PhMediaDecoder decoder;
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
  return frame;
}
