#include "asset/preview/PhSubResourcePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhMaterial3dPreview.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

#include <cstring>

struct PhSubResourcePreviewProvider::Impl {
  PhMaterial3dPreview materialPreview;
  PhScene3dPreview meshPreview;
};

PhSubResourcePreviewProvider::PhSubResourcePreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhSubResourcePreviewProvider::~PhSubResourcePreviewProvider() = default;

bool PhSubResourcePreviewProvider::handles(const PhAsset &asset) const {
  return PhTypeRegistry::isDerivedFrom(asset.typeName, "TextureResource") ||
         PhTypeRegistry::isDerivedFrom(asset.typeName, "Material3dResource") ||
         PhTypeRegistry::isDerivedFrom(asset.typeName, "Mesh3dResource");
}

std::shared_ptr<PhImage> PhSubResourcePreviewProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::instance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;

  // Publish the owning container's subresources if not yet open.
  const std::string ownerId = PhSubAsset::ownerOf(asset.id);
  if (!rs->isCreated(asset.id))
    as->openAssetById(ownerId);
  auto resource = rs->findById(asset.id);
  if (!resource)
    return nullptr;
  resource->load();

  if (auto texture = std::dynamic_pointer_cast<PhTextureResource>(resource)) {
    // A texture lends its pixels; a preview is handed out and kept. Copying is
    // what makes the second true without the first having to give up ownership
    // -- and this runs once per thumbnail, not once per frame.
    auto shared = texture->acquireImage();
    if (!shared || !shared->isValid())
      return nullptr;
    auto copy = std::make_shared<PhImage>();
    copy->resize(shared->width(), shared->height(), shared->format());
    std::memcpy(copy->data(), shared->data(), shared->totalBytes());
    return copy;
  }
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
