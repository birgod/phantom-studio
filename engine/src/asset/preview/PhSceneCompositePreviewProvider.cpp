#include "asset/preview/PhSceneCompositePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"
#include "scene/composite/components/PhDrawingLayerComponent.hpp"
#include "scene/composite/components/PhLayerModifierComponent.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhSpriteLayerComponent.hpp"
#include "scene/composite/components/PhSvgLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

template <typename... T> bool isOneOf(PhLayerComponent &component) {
  return (dynamic_cast<T *>(&component) || ...);
}

// Whether a component shows something of itself and of files alone. No other
// is run for a picture of the scene: that would open its cameras and microphone
// and play its movies.
bool showsItself(PhLayerComponent &component) {
  if (component.script())
    return false;
  if (const auto *sprite = dynamic_cast<PhSpriteLayerComponent *>(&component))
    return dynamic_cast<PhImageTextureResource *>(sprite->texture().get());
  return isOneOf<PhShapeLayerComponent, PhShapePartLayerComponent,
                 PhTextLayerComponent, PhLayerModifierComponent,
                 PhSvgLayerComponent, PhLottieLayerComponent,
                 PhDrawingLayerComponent, PhRendererLayerComponent>(component);
}

void collectShowing(PhLayer &layer, std::vector<PhLayerComponent *> &out) {
  if (!layer.isShown())
    return;
  for (PhLayerComponent *component : layer.allComponents())
    if (component && component->isEnabled() && showsItself(*component))
      out.push_back(component);
  for (size_t i = 0; i < layer.childCount(); ++i)
    if (PhLayer *child = layer.getChild(i))
      collectShowing(*child, out);
}

} // namespace

// The renderer is reused across jobs; the provider only ever runs on the
// single main-thread drain.
struct PhSceneCompositePreviewProvider::Impl {
  PhSceneCompositeRenderer renderer;
};

PhSceneCompositePreviewProvider::PhSceneCompositePreviewProvider()
    : _impl(std::make_unique<Impl>()) {}

PhSceneCompositePreviewProvider::~PhSceneCompositePreviewProvider() = default;

std::shared_ptr<PhImage> PhSceneCompositePreviewProvider::generate(
    const PhAsset &asset, const std::string &sourcePath, int size) {
  PhSceneComposite scene;
  // Fresh ids: a throwaway copy must not claim the live scene's (see
  // PhScene3dArchive::instantiateScene).
  if (!PhSceneCompositeArchive::instantiateSceneFromFile(
          scene, sourcePath,
          PhEngine::instance().findSubsystem<PhAssetServer>()))
    return nullptr;

  // Frame the largest canvas (pivot is centered, so its position is its world
  // center). Nothing to show without a canvas.
  const std::vector<PhLayer *> canvases = scene.canvases();
  PhLayer *framed = nullptr;
  float bestArea = 0.0f;
  for (auto *canvas : canvases) {
    const float area = canvas->size().x() * canvas->size().y();
    if (area >= bestArea) {
      bestArea = area;
      framed = canvas;
    }
  }
  if (!framed)
    return nullptr;

  const PhVector2f center = framed->position();
  const float extent = std::max({framed->size().x(), framed->size().y(), 1.0f});
  // Fit the canvas in the square viewport with a small margin.
  const float zoom = static_cast<float>(size) / extent * 0.95f;
  scene.setViewportSize(size, size);
  scene.setViewZoom(zoom);
  scene.setViewOffset(-zoom * center.x(), zoom * center.y());

  std::vector<PhLayerComponent *> showing;
  collectShowing(*scene.rootLayer(), showing);
  for (PhLayerComponent *component : showing)
    component->loadNode();

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  for (PhLayerComponent *component : showing)
    component->updateNodeContent();
  if (_impl->renderer.width() != size || _impl->renderer.height() != size)
    _impl->renderer.setSize(size, size);
  _impl->renderer.setClearColor(PhColor::Transparent);
  if (!_impl->renderer.render(scene))
    return nullptr;
  const PhImage *frame = _impl->renderer.image();
  if (!frame || !frame->isValid())
    return nullptr;

  // Deep copy: the renderer's image is overwritten by the next render.
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}
