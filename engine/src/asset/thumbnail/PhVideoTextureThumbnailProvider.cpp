#include "PhVideoTextureThumbnailProvider.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhMediaPlayerResource.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhMediaThumbnailProvider.hpp"
#include "PhResourceServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVideoTextureResource.hpp"

bool PhVideoTextureThumbnailProvider::canHandle(
    const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhVideoTextureResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage> PhVideoTextureThumbnailProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.getSubsystem<PhResourceServer>();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id, rs);
  auto texture =
      std::dynamic_pointer_cast<PhVideoTextureResource>(rs->getById(asset.id));
  if (!texture)
    return nullptr;
  texture->load();

  auto *player = texture->getPlayer().get();
  if (!player)
    return nullptr;
  std::string mediaPath = player->getSourcePath();
  if (mediaPath.empty())
    if (auto *source = player->getSource().get())
      mediaPath = source->getSourcePath();
  if (mediaPath.empty())
    return nullptr;
  return PhMediaThumbnailProvider::decodePosterFrame(
      PhFilePath::resolveString(mediaPath));
}
