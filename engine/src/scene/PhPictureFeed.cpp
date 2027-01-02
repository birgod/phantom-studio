#include "scene/PhPictureFeed.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "resource/texture/PhCanvasTextureResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhCanvasFeed.hpp"

#include <utility>

bool PhPictureFeed::hasFrame() const {
  return canvas ? canvas->hasFrame() : camera && camera->hasFrame();
}

PhTextureResource *PhPictureFeed::texture() const {
  if (!hasFrame())
    return nullptr;
  return canvas ? static_cast<PhTextureResource *>(&canvas->texture())
                : &camera->texture();
}

PhVector2f PhPictureFeed::size() const {
  const PhTextureResource *shown = texture();
  const PhGpuTexture *gpu = shown ? shown->gpuTexture() : nullptr;
  return gpu ? PhVector2f(static_cast<float>(gpu->width()),
                          static_cast<float>(gpu->height()))
             : PhVector2f(0.0f, 0.0f);
}

void PhPictureFeed::seek(int width, int height, bool background) {
  if (!picture.canvasId.empty()) {
    if (!canvas)
      canvas = PhCanvasFeed::acquire(picture.sceneId, picture.canvasId);
    return;
  }
  const PhCameraFeedPicture wanted{.background = background};
  const auto fits = [&](const std::shared_ptr<PhCameraFeed> &feed) {
    return feed && feed->width() == width && feed->height() == height &&
           feed->picture() == wanted;
  };
  if (fits(camera)) {
    resized.reset();
    return;
  }
  if (!fits(resized))
    resized = PhCameraFeed::acquire(picture.sceneId, picture.cameraId, width,
                                    height, wanted);
  if (!camera || (resized && resized->hasFrame()))
    camera = std::exchange(resized, nullptr);
}