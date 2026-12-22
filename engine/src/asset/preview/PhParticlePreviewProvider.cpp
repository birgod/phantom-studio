#include "asset/preview/PhParticlePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

struct PhParticlePreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhParticlePreviewProvider::PhParticlePreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhParticlePreviewProvider::~PhParticlePreviewProvider() = default;

std::shared_ptr<PhImage>
PhParticlePreviewProvider::generate(const PhAsset &asset, const std::string &,
                                    int size) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!resources || !assets)
    return nullptr;
  if (!resources->isCreated(asset.id))
    assets->openAssetById(asset.id);
  auto particles = std::dynamic_pointer_cast<PhParticleResource>(
      resources->findById(asset.id));
  if (!particles)
    return nullptr;
  particles->load();
  if (!_impl->preview.openParticles(std::move(particles)))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
