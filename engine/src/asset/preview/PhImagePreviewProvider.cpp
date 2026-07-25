#include "PhImagePreviewProvider.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

std::shared_ptr<PhImage>
PhImagePreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()))
    return nullptr;
  return image;
}
