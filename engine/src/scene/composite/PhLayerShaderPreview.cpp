#include "scene/composite/PhLayerShaderPreview.hpp"

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "render/PhTexturePool.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShaderGraphLayerComponent.hpp"
#include "scene/composite/components/PhSpriteLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <utility>

namespace {

constexpr int kPictureWidth = 480;
constexpr int kPictureHeight = 270;

// Every hue from side to side, lighter at the top; a white disc on the left,
// fine checks on the right.
PhColor pictureAt(float x, float y) {
  const float aspect = static_cast<float>(kPictureWidth) / kPictureHeight;
  const float dx = (x - 0.27f) * aspect;
  const float dy = y - 0.45f;
  if (dx * dx + dy * dy < 0.2f * 0.2f)
    return PhColor(0.96f, 0.96f, 0.94f, 1.0f);
  if (x > 0.62f && x < 0.86f && y > 0.28f && y < 0.7f) {
    const int column = static_cast<int>(x * aspect * 24.0f);
    const int row = static_cast<int>(y * 24.0f);
    const float grey = (column + row) % 2 ? 0.9f : 0.12f;
    return PhColor(grey, grey, grey, 1.0f);
  }
  const auto channel = [&](float offset) {
    const float hue = std::abs(std::fmod(x + offset, 1.0f) * 6.0f - 3.0f);
    const float full = std::clamp(hue - 1.0f, 0.0f, 1.0f);
    return (0.3f + 0.7f * full) * (1.0f - 0.7f * y);
  };
  return PhColor(channel(0.0f), channel(2.0f / 3.0f), channel(1.0f / 3.0f),
                 1.0f);
}

std::shared_ptr<PhImageTextureResource> makePicture() {
  auto image = std::make_shared<PhImage>(kPictureWidth, kPictureHeight,
                                         PhImage::Format::RGBA8);
  for (int y = 0; y < kPictureHeight; ++y)
    for (int x = 0; x < kPictureWidth; ++x)
      image->setPixel(
          x, y,
          pictureAt((x + 0.5f) / kPictureWidth, (y + 0.5f) / kPictureHeight));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  return texture;
}

} // namespace

struct PhLayerShaderPreview::Impl {
  std::unique_ptr<PhSceneComposite> scene;
  std::shared_ptr<PhImageTextureResource> picture;
  PhLayer *canvasLayer = nullptr;
  PhLayer *layer = nullptr;
  PhCanvasLayerComponent *canvas = nullptr;
  PhShaderGraphLayerComponent *drawn = nullptr;

  void ensureScene() {
    if (scene)
      return;
    scene = std::make_unique<PhSceneComposite>();
    canvasLayer = scene->rootLayer()->createChild("PreviewCanvas");
    auto canvasComponent = std::make_shared<PhCanvasLayerComponent>();
    canvasComponent->setBackgroundColor(PhColor::Transparent);
    canvas = canvasComponent.get();
    canvasLayer->addComponent(std::move(canvasComponent));

    layer = canvasLayer->createChild("PreviewLayer");
    picture = makePicture();
    auto sprite = std::make_shared<PhSpriteLayerComponent>();
    sprite->setTexture(PhRef<PhTextureResource>(picture));
    layer->addComponent(std::move(sprite));
    auto component = std::make_shared<PhShaderGraphLayerComponent>();
    drawn = component.get();
    layer->addComponent(std::move(component));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  }
};

PhLayerShaderPreview::PhLayerShaderPreview()
    : _impl(std::make_unique<Impl>()) {}

PhLayerShaderPreview::~PhLayerShaderPreview() = default;

std::shared_ptr<PhImage> PhLayerShaderPreview::render(
    const std::shared_ptr<PhLayerShaderResource> &shader, int width) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!shader || width <= 0 || !gpu || !gpu->device())
    return nullptr;
  _impl->ensureScene();
  const int height = std::max(1, width * kPictureHeight / kPictureWidth);
  const PhVector2f size(static_cast<float>(width), static_cast<float>(height));
  _impl->canvasLayer->setSize(size);
  _impl->layer->setSize(size);
  _impl->drawn->setGraph(PhRef<PhLayerShaderResource>(shader));

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  _impl->picture->update();
  // A picture for each call: a canvas is drawn once an epoch.
  _impl->scene->beginRenderEpoch();
  int drawnWidth = 0;
  int drawnHeight = 0;
  auto texture = _impl->canvas->renderToTexture(drawnWidth, drawnHeight);
  // Not kept alive by a preview.
  _impl->drawn->setGraph({});
  auto cb = gpu->device()->acquireCommandBuffer();
  if (!texture || !cb || !cb->isValid())
    return nullptr;
  if (texture->format() != PhGpuTextureFormat::RGBA8) {
    auto in8Bits = PhTexturePool::take(static_cast<uint32_t>(drawnWidth),
                                       static_cast<uint32_t>(drawnHeight),
                                       PhGpuTextureFormat::RGBA8);
    const auto sampler = PhColorConvertBlit::newSampler();
    if (!in8Bits || !sampler ||
        !PhColorConvertBlit::draw(*cb, *texture, *sampler, *in8Bits))
      return nullptr;
    texture = std::move(in8Bits);
  }
  auto image = std::make_shared<PhImage>(drawnWidth, drawnHeight,
                                         PhImage::Format::RGBA8);
  if (!texture->download(*cb, image->data()))
    return nullptr;
  cb->submit(/*waitForIdle=*/true);
  PhImageOps::unpremultiply(*image);
  return image;
}
