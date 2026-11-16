#include "asset/preview/PhMediaTexturePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/preview/PhMediaPreviewProvider.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "resource/texture/PhMediaTextureResource.hpp"

std::shared_ptr<PhImage> PhMediaTexturePreviewProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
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
