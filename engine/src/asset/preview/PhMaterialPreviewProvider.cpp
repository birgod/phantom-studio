#include "PhMaterialPreviewProvider.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhMaterial3dPreview.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhResourceServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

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
  auto *rs = engine.getSubsystem<PhResourceServer>();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id, rs);
  auto material =
      std::dynamic_pointer_cast<PhMaterial3dResource>(rs->getById(asset.id));
  if (!material)
    return nullptr;
  material->load();
  return _impl->preview.render(material, size);
}
