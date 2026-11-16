#include "asset/preview/PhScene3dPreviewProvider.hpp"

#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

// The preview session (and its GPU targets) is reused across jobs; the
// provider only ever runs on the single thumbnail worker thread.
struct PhScene3dPreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhScene3dPreviewProvider::PhScene3dPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhScene3dPreviewProvider::~PhScene3dPreviewProvider() = default;

std::shared_ptr<PhImage>
PhScene3dPreviewProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  if (!_impl->preview.open(sourcePath))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
