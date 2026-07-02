#include "PhImageThumbnailProvider.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

bool PhImageThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhImageTextureResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhImageThumbnailProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()))
    return nullptr;
  return image;
}
