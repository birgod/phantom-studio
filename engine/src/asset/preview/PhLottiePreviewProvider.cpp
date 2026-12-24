#include "asset/preview/PhLottiePreviewProvider.hpp"

#include "PhEngine.hpp"
#include "animation/PhLottie.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "render/PhVectorRenderer2d.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

std::shared_ptr<PhImage>
PhLottiePreviewProvider::generate(const PhAsset &,
                                  const std::string &sourcePath, int size) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhLottie lottie;
  if (size <= 0 || !gpu || !gpu->device() || !lottie.open(sourcePath))
    return nullptr;
  const float scale =
      static_cast<float>(size) / std::max(lottie.width(), lottie.height());
  const int width =
      std::max(1, static_cast<int>(std::lround(lottie.width() * scale)));
  const int height =
      std::max(1, static_cast<int>(std::lround(lottie.height() * scale)));
  auto image = std::make_shared<PhImage>(width, height, PhImage::Format::RGBA8);
  PhVectorCanvas2d canvas(width, height);
  PhVectorRenderer2d renderer;
  // Many come in from nothing and go out into it.
  for (const float at : {0.5f, 0.3f, 0.7f, 0.0f, 1.0f}) {
    canvas.reset(width, height);
    lottie.draw(lottie.frameCount() * at, canvas);
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    auto target = gpu->device()->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(width, height);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    auto commands = gpu->device()->acquireCommandBuffer();
    if (!target->create() || !commands || !commands->isValid() ||
        !renderer.draw(*commands, canvas, *target) ||
        !target->download(*commands, image->data()))
      return nullptr;
    const uint8_t *texels = image->data();
    bool shows = false;
    for (size_t i = 3; i < image->totalBytes() && !shows; i += 4)
      shows = texels[i] > 0;
    if (shows)
      break;
  }
  PhImageOps::unpremultiply(*image);
  return image;
}
