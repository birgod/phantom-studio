#include "PhSceneThumbnailProvider.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dPreview.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

// The preview session (and its GPU targets) is reused across jobs; the
// provider only ever runs on the single main-thread drain.
struct PhSceneThumbnailProvider::Impl {
  PhScene3dPreview preview;
};

PhSceneThumbnailProvider::PhSceneThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhSceneThumbnailProvider::~PhSceneThumbnailProvider() = default;

bool PhSceneThumbnailProvider::canHandle(const PhAsset &asset) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset.typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhScene3d>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhSceneThumbnailProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  if (!_impl->preview.openScene(sourcePath))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
