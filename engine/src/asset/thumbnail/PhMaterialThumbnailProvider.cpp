#include "PhMaterialThumbnailProvider.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhMaterial3dPreview.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhResourceServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

struct PhMaterialThumbnailProvider::Impl {
  PhMaterial3dPreview preview;
};

PhMaterialThumbnailProvider::PhMaterialThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhMaterialThumbnailProvider::~PhMaterialThumbnailProvider() = default;

bool PhMaterialThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhMaterial3dResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhMaterialThumbnailProvider::generate(const PhAsset &asset,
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
