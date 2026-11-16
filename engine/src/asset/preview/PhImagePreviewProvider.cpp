#include "asset/preview/PhImagePreviewProvider.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/texture/PhImageTextureResource.hpp"

std::shared_ptr<PhImage>
PhImagePreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()))
    return nullptr;
  return image;
}
