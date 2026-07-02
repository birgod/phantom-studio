#include "PhScene3dThumbnailProvider.hpp"
#include "PhScene3dPreview.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

// The preview session (and its GPU targets) is reused across jobs; the
// provider only ever runs on the single thumbnail worker thread.
struct PhScene3dThumbnailProvider::Impl {
  PhScene3dPreview preview;
};

PhScene3dThumbnailProvider::PhScene3dThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhScene3dThumbnailProvider::~PhScene3dThumbnailProvider() = default;

bool PhScene3dThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhSceneContainer3dResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhScene3dThumbnailProvider::generate(const PhAsset &asset,
                                     const std::string &sourcePath, int size) {
  if (!_impl->preview.open(sourcePath))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
