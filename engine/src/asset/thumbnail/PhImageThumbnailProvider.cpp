#include "PhImageThumbnailProvider.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

std::shared_ptr<PhImage>
PhImageThumbnailProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()))
    return nullptr;
  return image;
}
