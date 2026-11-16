#include "asset/preview/PhSceneCompositePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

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
          PhEngine::getInstance().findSubsystem<PhAssetServer>()))
    return nullptr;

  // Frame the largest canvas (pivot is centered, so its position is its world
  // center). Nothing to show without a canvas.
  const std::vector<PhLayer *> canvases = scene.getCanvases();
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

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  scene.updateContent();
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
