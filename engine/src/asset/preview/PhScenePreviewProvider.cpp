#include "asset/preview/PhScenePreviewProvider.hpp"

#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

// The preview session (and its GPU targets) is reused across jobs; the
// provider only ever runs on the single main-thread drain.
struct PhScenePreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhScenePreviewProvider::PhScenePreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhScenePreviewProvider::~PhScenePreviewProvider() = default;

std::shared_ptr<PhImage>
PhScenePreviewProvider::generate(const PhAsset &asset,
                                 const std::string &sourcePath, int size) {
  if (!_impl->preview.openScene(sourcePath))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
