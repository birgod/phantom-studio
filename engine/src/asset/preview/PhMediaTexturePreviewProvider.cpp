#include "PhMediaTexturePreviewProvider.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhMediaPreviewProvider.hpp"
#include "PhMediaTextureResource.hpp"
#include "PhMovieResource.hpp"
#include "PhResourceServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

std::shared_ptr<PhImage> PhMediaTexturePreviewProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.getSubsystem<PhResourceServer>();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id);
  auto texture =
      std::dynamic_pointer_cast<PhMediaTextureResource>(rs->getById(asset.id));
  if (!texture)
    return nullptr;
  texture->load();

  // Only a file has a frame to show without opening a device: this is the one
  // place the four inputs are not interchangeable, because a poster frame is a
  // position in a recording.
  auto source =
      std::dynamic_pointer_cast<PhMovieResource>(texture->getSource().shared());
  if (!source)
    return nullptr;
  const std::string mediaPath = source->getSourcePath();
  if (mediaPath.empty())
    return nullptr;
  return PhMediaPreviewProvider::decodePosterFrame(
      PhFilePath::resolveString(mediaPath));
}
