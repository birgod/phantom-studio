#include "asset/preview/PhMaterialPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhGraphMaterial3dResource.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhShaderGraphResource.hpp"
#include "scene/3d/PhMaterial3dPreview.hpp"

#include <chrono>

namespace {
constexpr std::chrono::seconds kCompileTimeout{2};
}

struct PhMaterialPreviewProvider::Impl {
  PhMaterial3dPreview preview;
};

PhMaterialPreviewProvider::PhMaterialPreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhMaterialPreviewProvider::~PhMaterialPreviewProvider() = default;

std::shared_ptr<PhImage>
PhMaterialPreviewProvider::generate(const PhAsset &asset,
                                    const std::string &sourcePath, int size) {
  auto &engine = PhEngine::instance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id);
  const auto resource = rs->findById(asset.id);
  if (!resource)
    return nullptr;
  resource->load();
  auto material = std::dynamic_pointer_cast<PhMaterial3dResource>(resource);
  auto graph = std::dynamic_pointer_cast<PhShaderGraphResource>(resource);
  if (graph) {
    // What a material of it looks like before it sets anything.
    auto plain = std::make_shared<PhGraphMaterial3dResource>();
    plain->setGraph(PhRef<PhShaderGraphResource>(graph));
    material = std::move(plain);
  } else if (auto drawn = std::dynamic_pointer_cast<PhGraphMaterial3dResource>(
                 material)) {
    graph = drawn->graph().shared();
  }
  if (!material)
    return nullptr;
  // The picture is kept: not one of the placeholder it draws until then.
  if (graph) {
    graph->load();
    if (!graph->waitBuilt(kCompileTimeout) || !graph->program())
      return nullptr;
  }
  return _impl->preview.render(material, size);
}
