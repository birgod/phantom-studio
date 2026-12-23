#include "asset/preview/PhImagePreviewProvider.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/texture/PhImageTextureResource.hpp"

std::shared_ptr<PhImage>
PhImagePreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  auto image = std::make_shared<PhImage>();
  if (!PhReadImage(sourcePath, *image))
    return nullptr;
  // Light is shown as an SDR output shows it.
  if (PhImageOps::needsExpansion(image->format()))
    return PhImageOps::convert(*image, PhPixelFormat::RGBA8);
  return image;
}
