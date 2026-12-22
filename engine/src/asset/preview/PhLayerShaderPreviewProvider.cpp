#include "asset/preview/PhLayerShaderPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"
#include "scene/composite/PhLayerShaderPreview.hpp"

#include <chrono>

namespace {
constexpr std::chrono::seconds kCompileTimeout{2};
}

struct PhLayerShaderPreviewProvider::Impl {
  PhLayerShaderPreview preview;
};

PhLayerShaderPreviewProvider::PhLayerShaderPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhLayerShaderPreviewProvider::~PhLayerShaderPreviewProvider() = default;

std::shared_ptr<PhImage> PhLayerShaderPreviewProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!resources || !assets)
    return nullptr;
  if (!resources->isCreated(asset.id))
    assets->openAssetById(asset.id);
  const auto shader = std::dynamic_pointer_cast<PhLayerShaderResource>(
      resources->findById(asset.id));
  if (!shader)
    return nullptr;
  shader->load();
  // The picture is kept: not one of the layer without its shader.
  if (!shader->waitBuilt(kCompileTimeout) || !shader->program())
    return nullptr;
  return _impl->preview.render(shader, size);
}
