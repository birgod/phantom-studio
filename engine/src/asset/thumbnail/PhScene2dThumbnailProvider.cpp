#include "PhScene2dThumbnailProvider.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhNode2d.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dArchive.hpp"
#include "PhScene2dRenderer.hpp"
#include "PhSceneRuntime.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>

// The renderer is reused across jobs; the provider only ever runs on the
// single main-thread drain.
struct PhScene2dThumbnailProvider::Impl {
  PhScene2dRenderer renderer;
};

PhScene2dThumbnailProvider::PhScene2dThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhScene2dThumbnailProvider::~PhScene2dThumbnailProvider() = default;

bool PhScene2dThumbnailProvider::canHandle(const PhAsset &asset) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset.typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhScene2d>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhScene2dThumbnailProvider::generate(const PhAsset &asset,
                                     const std::string &sourcePath, int size) {
  PhScene2d scene;
  // Fresh ids: a throwaway copy must not claim the live scene's (see
  // PhScene3dArchive::instantiateScene).
  if (!PhScene2dArchive::instantiateSceneFromFile(
          scene, sourcePath,
          PhEngine::getInstance().getSubsystem<PhAssetServer>()))
    return nullptr;

  // Frame the largest canvas (pivot is centered, so its position is its world
  // center). Nothing to show without a canvas.
  const std::vector<PhNode2d *> canvases = scene.getCanvases();
  PhNode2d *framed = nullptr;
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
  scene.updateTextures();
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
