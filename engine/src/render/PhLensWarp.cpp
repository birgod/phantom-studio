#include "PhLensWarp.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhPostProcessChain.hpp"
#include <algorithm>
#include <cmath>

namespace {

// As lens_warp.frag.hlsl reads it.
constexpr int kMapColumns = 65;
constexpr int kMapRows = 37;
// How much wider than the picture the scene may be drawn. A fisheye sees
// further than any straight frame can, so this is where it stops: what it would
// see beyond is left empty.
constexpr float kMostOverscan = 2.0f;
constexpr int kLargestTarget = 8192;
constexpr int kTargetStep = 64;

struct PipelineCache {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline() {
  PipelineCache &cache = pipelineCache();
  if (cache.pipeline && cache.pipeline->isValid())
    return cache.pipeline.get();
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      PipelineCache &cache = pipelineCache();
      cache.pipeline.reset();
      cache.shader.reset();
      cache.teardownServer = nullptr;
    });
  }
  PhGpuDevice *device = gs->getDevice();
  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/lens_warp.frag.spv")) {
    PH_LOG_ERROR("PhLensWarp: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(2);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhPostProcessChain::HdrFormat};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhLensWarp: pipeline create failed");
    return nullptr;
  }
  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  return cache.pipeline.get();
}

std::unique_ptr<PhGpuTexture> makeTarget(PhGpuDevice &device, int width,
                                         int height, PhGpuTextureFormat format,
                                         PhGpuTextureUsage usage,
                                         PhGpuSampleCount samples) {
  auto texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(format);
  texture->setUsage(usage);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  texture->setSampleCount(samples);
  if (!texture->create())
    return nullptr;
  return texture;
}

std::unique_ptr<PhGpuSampler> makeSampler(PhGpuDevice &device,
                                          PhGpuSamplerFilter filter) {
  auto sampler = device.newSampler();
  sampler->setMinFilter(filter);
  sampler->setMagFilter(filter);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return nullptr;
  return sampler;
}

} // namespace

struct PhLensWarp::Impl {
  PhCameraIntrinsics lens;
  bool hasLens = false;
  PhMatrix4f overscan = PhMatrix4f::Identity();
  int width = 0;
  int height = 0;
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  std::unique_ptr<PhGpuTexture> scene;
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuTexture> msaaScene;
  std::unique_ptr<PhGpuTexture> msaaDepth;
  std::unique_ptr<PhGpuTexture> map;
  std::unique_ptr<PhGpuSampler> sceneSampler;
  std::unique_ptr<PhGpuSampler> mapSampler;
  PhImage mapImage{kMapColumns, kMapRows, PhPixelFormat::RGBA32F};

  // The straight frame this lens needs, and for each corner of the map's cells
  // where in that frame it looks.
  void lay(const PhCameraIntrinsics &k) {
    const float w = static_cast<float>(k.width);
    const float h = static_cast<float>(k.height);
    // The picture's edges, straight: half a pixel outside the outer centres.
    const float frameLeft = (-0.5f - k.cx) / k.fx;
    const float frameRight = (w - 0.5f - k.cx) / k.fx;
    const float frameTop = (-0.5f - k.cy) / k.fy;
    const float frameBottom = (h - 0.5f - k.cy) / k.fy;
    const float frameWidth = frameRight - frameLeft;
    const float frameHeight = frameBottom - frameTop;

    std::vector<PhVector2f> rays(kMapColumns * kMapRows);
    float left = frameLeft, right = frameRight;
    float top = frameTop, bottom = frameBottom;
    for (int row = 0; row < kMapRows; ++row)
      for (int column = 0; column < kMapColumns; ++column) {
        const float px = static_cast<float>(column) /
                             static_cast<float>(kMapColumns - 1) * w -
                         0.5f;
        const float py =
            static_cast<float>(row) / static_cast<float>(kMapRows - 1) * h -
            0.5f;
        const PhVector2f ray =
            k.undistort(PhVector2f((px - k.cx) / k.fx, (py - k.cy) / k.fy));
        rays[static_cast<size_t>(row) * kMapColumns + column] = ray;
        left = std::min(left, ray.x());
        right = std::max(right, ray.x());
        top = std::min(top, ray.y());
        bottom = std::max(bottom, ray.y());
      }
    const float spareX = 0.5f * frameWidth * (kMostOverscan - 1.0f);
    const float spareY = 0.5f * frameHeight * (kMostOverscan - 1.0f);
    left = std::max(left, frameLeft - spareX);
    right = std::min(right, frameRight + spareX);
    top = std::max(top, frameTop - spareY);
    bottom = std::min(bottom, frameBottom + spareY);

    // The straight frame's pixels keep their size, so nothing is lost at the
    // centre. Whole steps of them with the edges moved to match, so a lens
    // whose zoom is being turned does not reallocate its targets each frame.
    const auto fit = [](float &low, float &high, float frame, float pixels) {
      const float range = high - low;
      const int steps = static_cast<int>(
          std::ceil(pixels * range / frame / static_cast<float>(kTargetStep)));
      const int size = steps * kTargetStep;
      if (size > kLargestTarget)
        return kLargestTarget;
      const float spare = static_cast<float>(size) * frame / pixels - range;
      low -= 0.5f * spare;
      high += 0.5f * spare;
      return size;
    };
    width = fit(left, right, frameWidth, w);
    height = fit(top, bottom, frameHeight, h);

    // From the camera's clip space, where the straight frame is -1 to 1 (y up),
    // to one where this wider one is.
    const float a = frameWidth / (right - left);
    const float d = frameHeight / (bottom - top);
    overscan = PhMatrix4f::Identity();
    overscan(0, 0) = a;
    overscan(0, 3) = 2.0f * (frameLeft - left) / (right - left) - 1.0f + a;
    overscan(1, 1) = d;
    overscan(1, 3) = 1.0f - 2.0f * (frameTop - top) / (bottom - top) - d;

    auto *out = reinterpret_cast<float *>(mapImage.data());
    for (size_t i = 0; i < rays.size(); ++i) {
      out[i * 4] = (rays[i].x() - left) / (right - left);
      out[i * 4 + 1] = (rays[i].y() - top) / (bottom - top);
      out[i * 4 + 2] = 0.0f;
      out[i * 4 + 3] = 1.0f;
    }
  }

  bool build(PhGpuDevice &device) {
    const auto hdr = PhPostProcessChain::HdrFormat;
    const bool sized = scene && static_cast<int>(scene->width()) == width &&
                       static_cast<int>(scene->height()) == height;
    if (!sized) {
      scene = makeTarget(device, width, height, hdr,
                         PhGpuTextureUsage::ColorTarget |
                             PhGpuTextureUsage::Sampler,
                         PhGpuSampleCount::Count1);
      depth = makeTarget(device, width, height, PhGpuTextureFormat::D32F,
                         PhGpuTextureUsage::DepthStencilTarget,
                         PhGpuSampleCount::Count1);
      msaaScene.reset();
      msaaDepth.reset();
    }
    if (sampleCount == PhGpuSampleCount::Count1) {
      msaaScene.reset();
      msaaDepth.reset();
    } else if (!msaaScene || msaaScene->sampleCount() != sampleCount) {
      msaaScene = makeTarget(device, width, height, hdr,
                             PhGpuTextureUsage::ColorTarget, sampleCount);
      msaaDepth =
          makeTarget(device, width, height, PhGpuTextureFormat::D32F,
                     PhGpuTextureUsage::DepthStencilTarget, sampleCount);
    }
    if (!map)
      map =
          makeTarget(device, kMapColumns, kMapRows, PhGpuTextureFormat::RGBA32F,
                     PhGpuTextureUsage::Sampler, PhGpuSampleCount::Count1);
    if (!sceneSampler)
      sceneSampler = makeSampler(device, PhGpuSamplerFilter::Linear);
    if (!mapSampler)
      mapSampler = makeSampler(device, PhGpuSamplerFilter::Nearest);
    return scene && depth && map && sceneSampler && mapSampler &&
           (sampleCount == PhGpuSampleCount::Count1 ||
            (msaaScene && msaaDepth));
  }
};

PhLensWarp::PhLensWarp() : _impl(std::make_unique<Impl>()) {}
PhLensWarp::~PhLensWarp() = default;

bool PhLensWarp::prepare(PhGpuCommandBuffer &commandBuffer,
                         const PhCameraIntrinsics &lens,
                         PhGpuSampleCount sampleCount) {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice() || !lens.isValid() || !ensurePipeline())
    return false;
  const bool changed = !_impl->hasLens || !(_impl->lens == lens);
  if (changed)
    _impl->lay(lens);
  _impl->sampleCount = sampleCount;
  if (!_impl->build(*gs->getDevice())) {
    _impl->hasLens = false;
    return false;
  }
  // Cycled: a frame in flight may still be reading the last one.
  if (changed && !_impl->map->uploadFromImage(commandBuffer, _impl->mapImage,
                                              /*cycle=*/true)) {
    _impl->hasLens = false;
    return false;
  }
  _impl->lens = lens;
  _impl->hasLens = true;
  return true;
}

const PhMatrix4f &PhLensWarp::overscan() const { return _impl->overscan; }
int PhLensWarp::width() const { return _impl->width; }
int PhLensWarp::height() const { return _impl->height; }
PhGpuTexture *PhLensWarp::sceneTarget() const { return _impl->scene.get(); }
PhGpuTexture *PhLensWarp::depthTarget() const { return _impl->depth.get(); }
PhGpuTexture *PhLensWarp::msaaSceneTarget() const {
  return _impl->msaaScene.get();
}
PhGpuTexture *PhLensWarp::msaaDepthTarget() const {
  return _impl->msaaDepth.get();
}

bool PhLensWarp::render(PhGpuCommandBuffer &commandBuffer,
                        PhGpuTexture &destination) {
  PhGpuPipeline *pipeline = ensurePipeline();
  if (!pipeline || !_impl->hasLens)
    return false;
  PhGpuColorTargetInfo target{};
  target.texture = &destination;
  // Every pixel is drawn, and cycled: a frame in flight may be reading the
  // last.
  target.clear = true;
  target.store = true;
  target.cycle = true;
  if (!commandBuffer.beginRenderPass(&target, 1))
    return false;
  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, *_impl->scene, *_impl->sceneSampler);
  commandBuffer.bindFragmentSampler(1, *_impl->map, *_impl->mapSampler);
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}
