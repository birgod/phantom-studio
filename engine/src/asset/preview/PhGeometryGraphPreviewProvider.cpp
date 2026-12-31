#include "asset/preview/PhGeometryGraphPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "scene/3d/PhScene3dPreview.hpp"

#include <chrono>

namespace {
constexpr std::chrono::seconds kCompileTimeout{4};
}

struct PhGeometryGraphPreviewProvider::Impl {
  PhScene3dPreview preview;
};

PhGeometryGraphPreviewProvider::PhGeometryGraphPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhGeometryGraphPreviewProvider::~PhGeometryGraphPreviewProvider() = default;

std::shared_ptr<PhImage>
PhGeometryGraphPreviewProvider::generate(const PhAsset &asset,
                                         const std::string &, int size) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!resources || !assets)
    return nullptr;
  if (!resources->isCreated(asset.id))
    assets->openAssetById(asset.id);
  auto graph = std::dynamic_pointer_cast<PhGeometryGraphResource>(
      resources->findById(asset.id));
  if (!graph)
    return nullptr;
  graph->load();
  // The picture is kept: not one of nothing, for want of a shader or a shape.
  if (!graph->waitBuilt(kCompileTimeout) ||
      !_impl->preview.openGeometryGraph(std::move(graph)) ||
      !_impl->preview.settle(kCompileTimeout)) {
    _impl->preview.close();
    return nullptr;
  }
  auto frame = _impl->preview.render(size);
  _impl->preview.close();
  return frame;
}
