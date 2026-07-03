#include "PhSubResourceThumbnailProvider.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhMaterial3dPreview.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3dPreview.hpp"
#include "PhTextureResource.hpp"

struct PhSubResourceThumbnailProvider::Impl {
  PhMaterial3dPreview materialPreview;
  PhScene3dPreview meshPreview;
};

PhSubResourceThumbnailProvider::PhSubResourceThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhSubResourceThumbnailProvider::~PhSubResourceThumbnailProvider() = default;

bool PhSubResourceThumbnailProvider::canHandle(const PhAsset &asset) const {
  return asset.id.find('#') != std::string::npos;
}

std::shared_ptr<PhImage> PhSubResourceThumbnailProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.getSubsystem<PhResourceServer>();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;

  // Publish the owning container's subresources if not yet open.
  const std::string ownerId = asset.id.substr(0, asset.id.find('#'));
  if (!rs->isCreated(asset.id))
    as->openAssetById(ownerId, rs);
  auto resource = rs->getById(asset.id);
  if (!resource)
    return nullptr;
  resource->load();

  if (auto texture = std::dynamic_pointer_cast<PhTextureResource>(resource))
    return texture->acquireImage();
  if (auto material = std::dynamic_pointer_cast<PhMaterial3dResource>(resource))
    return _impl->materialPreview.render(material, size);
  if (auto mesh = std::dynamic_pointer_cast<PhMesh3dResource>(resource)) {
    if (!_impl->meshPreview.openMesh(std::move(mesh)))
      return nullptr;
    auto frame = _impl->meshPreview.render(size);
    _impl->meshPreview.close();
    return frame;
  }
  return nullptr;
}
