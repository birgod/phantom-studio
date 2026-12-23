#include "asset/preview/PhParticlePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhParticleGraphResource.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

#include <chrono>

namespace {
constexpr std::chrono::seconds kCompileTimeout{4};
}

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
  const auto resource = resources->findById(asset.id);
  if (!resource)
    return nullptr;
  resource->load();
  auto particles = std::dynamic_pointer_cast<PhParticleResource>(resource);
  auto graph = std::dynamic_pointer_cast<PhParticleGraphResource>(resource);
  const auto moves = particles ? particles->graph().shared() : graph;
  // The picture is kept: not one of how they would go without it.
  if (moves) {
    moves->load();
    if (!moves->waitBuilt(kCompileTimeout) || !moves->program())
      return nullptr;
  }
  if (!(graph ? _impl->preview.openParticleGraph(std::move(graph))
              : _impl->preview.openParticles(std::move(particles))))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
