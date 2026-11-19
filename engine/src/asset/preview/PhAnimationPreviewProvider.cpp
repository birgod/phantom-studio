#include "asset/preview/PhAnimationPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

struct PhAnimationPreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhAnimationPreviewProvider::PhAnimationPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhAnimationPreviewProvider::~PhAnimationPreviewProvider() = default;

bool PhAnimationPreviewProvider::handles(const PhAsset &asset) const {
  return PhSubAsset::isSubAsset(asset.id);
}

std::shared_ptr<PhImage>
PhAnimationPreviewProvider::generate(const PhAsset &asset,
                                     const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(PhSubAsset::ownerOf(asset.id));
  auto clip =
      std::dynamic_pointer_cast<PhAnimationClipResource>(rs->getById(asset.id));
  if (!clip)
    return nullptr;
  auto container = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      PhResourceContainer::ownerOf(*clip));
  if (!container || !_impl->preview.openAnimation(*container, std::move(clip)))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
