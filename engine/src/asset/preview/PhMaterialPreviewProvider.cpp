#include "asset/preview/PhMaterialPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/3d/PhMaterial3dPreview.hpp"

struct PhMaterialPreviewProvider::Impl {
  PhMaterial3dPreview preview;
};

PhMaterialPreviewProvider::PhMaterialPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhMaterialPreviewProvider::~PhMaterialPreviewProvider() = default;

std::shared_ptr<PhImage>
PhMaterialPreviewProvider::generate(const PhAsset &asset,
                                    const std::string &sourcePath, int size) {
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id);
  auto material =
      std::dynamic_pointer_cast<PhMaterial3dResource>(rs->getById(asset.id));
  if (!material)
    return nullptr;
  material->load();
  return _impl->preview.render(material, size);
}
