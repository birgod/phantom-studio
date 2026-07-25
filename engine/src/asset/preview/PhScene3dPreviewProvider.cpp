#include "PhScene3dPreviewProvider.hpp"
#include "PhScene3dPreview.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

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
