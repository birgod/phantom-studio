#include "asset/preview/PhSolidPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhSolidGraphResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

#include <chrono>

namespace {
constexpr std::chrono::seconds kCompileTimeout{4};
}

struct PhSolidPreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhSolidPreviewProvider::PhSolidPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhSolidPreviewProvider::~PhSolidPreviewProvider() = default;

std::shared_ptr<PhImage> PhSolidPreviewProvider::generate(const PhAsset &asset,
                                                          const std::string &,
                                                          int size) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!resources || !assets)
    return nullptr;
  if (!resources->isCreated(asset.id))
    assets->openAssetById(asset.id);
  auto graph = std::dynamic_pointer_cast<PhSolidGraphResource>(
      resources->findById(asset.id));
  if (!graph)
    return nullptr;
  graph->load();
  // The picture is kept: not one of nothing, for want of a shader.
  if (!graph->waitBuilt(kCompileTimeout) || !graph->program() ||
      !_impl->preview.openSolid(std::move(graph)))
    return nullptr;
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
