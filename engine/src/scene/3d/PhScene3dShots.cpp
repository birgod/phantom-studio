#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "render/PhLensWarp.hpp"
#include "render/PhSceneShot.hpp"
#include "render/PhShotRenderer.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/PhSceneShots3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

// Cameras drawn by a renderer that is not the engine's (PhShotRenderer): what
// it gives back goes where the scene's own light would be, and the rest of the
// way is the same.

namespace {
// Over `clear` where nothing covers it; straight where that shows nothing.
std::vector<uint16_t> lightOf(const PhShotPicture &picture,
                              const PhColor &clear) {
  std::vector<uint16_t> halves(picture.pixels.size());
  for (size_t i = 0; i + 3 < halves.size(); i += 4) {
    const float *from = picture.pixels.data() + i;
    const float cover = std::clamp(from[3], 0.0f, 1.0f);
    const float open = (1.0f - cover) * clear.a;
    const float whole = cover + open;
    const float scale = whole > 1e-4f ? 1.0f / whole : 1.0f;
    const float behind[3] = {clear.r, clear.g, clear.b};
    for (size_t k = 0; k < 3; ++k)
      halves[i + k] = phFloatToHalf(
          std::clamp((from[k] + behind[k] * open) * scale, 0.0f, 65504.0f));
    halves[i + 3] = phFloatToHalf(whole);
  }
  return halves;
}
} // namespace

bool PhScene3d::drawFeedsWith(PhShotRenderer &renderer,
                              const PhShotQuality &quality,
                              PhSceneShots3d &shots,
                              std::map<std::string, int> &leftOut,
                              std::string &error, const std::stop_token &stop) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  for (const auto &feed : PhCameraFeed::forScene(id())) {
    const auto *camera =
        dynamic_cast<PhCameraComponent3d *>(findObjectById(feed->cameraId()));
    const PhNode3d *node = camera ? camera->node() : nullptr;
    if (!node || !camera->isEnabled() || !node->isActiveInHierarchy())
      continue;
    if (camera->stereoLayout() != PhStereoLayout::None) {
      ++leftOut["camera with two eyes, drawn as ever"];
      continue;
    }
    if (!drawCameraWith(renderer, quality, shots, *camera, feed->texture(),
                        leftOut, error, stop))
      return false;
    feed->markFrame();
  }
  return true;
}

bool PhScene3d::drawCameraWith(
    PhShotRenderer &renderer, const PhShotQuality &quality,
    PhSceneShots3d &shots, const PhCameraComponent3d &camera,
    PhRenderTextureResource &target, std::map<std::string, int> &leftOut,
    std::string &error, const std::stop_token &stop) {
  error = "no GPU memory for the picture";
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = server ? server->device() : nullptr;
  target.syncTargets();
  PhGpuTexture *color = target.colorTarget();
  PhGpuTexture *scene = target.sceneTarget();
  auto commands = device ? device->acquireCommandBuffer() : nullptr;
  if (!color || !color->isValid() || !scene || !scene->isValid() || !commands)
    return false;
  PhMatrix4f viewProjection = camera.getViewProjectionMatrix(
      static_cast<float>(color->width()) / static_cast<float>(color->height()));
  // A lens that bends is drawn wider and straight, as ever.
  PhGpuTexture *into = scene;
  PhLensWarp *warp = nullptr;
  if (camera.bendsPicture()) {
    warp = &target.lensWarp();
    if (!warp->prepare(
            *commands,
            camera.intrinsics().filling(static_cast<int>(color->width()),
                                        static_cast<int>(color->height())),
            PhGpuSampleCount::Count1))
      return false;
    viewProjection = warp->overscan() * viewProjection;
    into = warp->sceneTarget();
  }

  const PhSceneShot shot =
      shots.take(*this, camera, viewProjection, static_cast<int>(into->width()),
                 static_cast<int>(into->height()), _impl->frameEffects);
  for (const auto &[what, count] : shot.leftOut)
    leftOut[what] += count;
  PhShotPicture drawn;
  if (!renderer.render(shot, quality, drawn, leftOut, error, stop))
    return false;
  if (drawn.width != shot.width || drawn.height != shot.height ||
      drawn.pixels.size() != size_t(drawn.width) * size_t(drawn.height) * 4) {
    error = "its picture is of another size";
    return false;
  }

  error = "its picture cannot be brought to the GPU";
  const auto halves = lightOf(drawn, target.sceneClearColor());
  const PhImage image(
      PhByteArray(reinterpret_cast<const uint8_t *>(halves.data()),
                  halves.size() * sizeof(uint16_t)),
      drawn.width, drawn.height, PhPixelFormat::RGBA16F);
  auto light = device->newTexture();
  light->setFormat(PhGpuTextureFormat::RGBA16F);
  light->setSize(static_cast<uint32_t>(drawn.width),
                 static_cast<uint32_t>(drawn.height));
  light->setUsage(PhGpuTextureUsage::Sampler);
  if (!light->create() || !light->uploadFromImage(*commands, image))
    return false;
  commands->blitTexture(*light, *into, 0, 0, drawn.width, drawn.height,
                        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  if (warp && !warp->render(*commands, *scene))
    return false;
  // Each of its pixels is the mean of what it shows: its edges are smooth.
  gradeView(target.postProcessChain());
  target.postProcessChain().setFxaaEnabled(false);
  if (!target.postProcess(*commands) ||
      !finishTextureLocked(*commands, target) ||
      !commands->submit(/*waitForIdle=*/false))
    return false;
  error.clear();
  return true;
}
