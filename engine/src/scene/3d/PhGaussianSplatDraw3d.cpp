#include "scene/3d/PhGaussianSplatDraw3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhGaussianSplats.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhFog.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/3d/PhGaussianSplatResource.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>

namespace {

struct SplatUniform {
  float mvp[16];
  float viewport[4];
  float camera[4];
  float params[4];
  float model[16];
};
static_assert(sizeof(SplatUniform) == 176);

// A new order is asked for once the camera has turned this far (the cosine)
// or moved this far in the splats' space.
constexpr float kTurned = 0.99995f;
constexpr float kMoved = 0.01f;

} // namespace

struct PhGaussianSplatDraw3d::Impl {
  // Of the colours; of the masks.
  std::unique_ptr<PhGpuShader> shaders[2];
  // One per sample count of the pass drawn in; the last one into the masks.
  static constexpr size_t kMarks = 4;
  std::shared_ptr<PhGpuPipeline> pipelines[kMarks + 1];

  // The order buffer and the centres it was sorted for.
  std::unique_ptr<PhGpuBuffer> order;
  uint32_t orderCapacity = 0;
  std::shared_ptr<const std::vector<PhVector3f>> orderedFor;
  PhVector3f askedAway = PhVector3f::Zero();
  PhVector3f askedFrom = PhVector3f::Zero();
  // The way the camera last looked: the first order for new splats is
  // sorted for it.
  PhVector3f lastAway = PhVector3f(0.0f, 0.0f, 1.0f);

  // The sorting thread: the newest request, and its answer.
  mutable std::mutex mutex;
  std::condition_variable_any wake;
  struct Request {
    std::shared_ptr<const std::vector<PhVector3f>> centres;
    PhVector3f away;
  };
  std::optional<Request> request;
  std::shared_ptr<const std::vector<PhVector3f>> sortedFor;
  std::vector<uint32_t> sorted;
  bool fresh = false;
  // A request taken and being sorted.
  bool busy = false;
  std::jthread sorter;

  void startSorter() {
    if (sorter.joinable())
      return;
    sorter = std::jthread([this](std::stop_token stop) {
      std::vector<uint32_t> order;
      while (!stop.stop_requested()) {
        Request job;
        {
          std::unique_lock lock(mutex);
          if (!wake.wait(lock, stop, [&] { return request.has_value(); }))
            return;
          job = std::move(*request);
          request.reset();
          busy = true;
        }
        phSortBackToFront(*job.centres, job.away, order);
        std::lock_guard lock(mutex);
        sortedFor = job.centres;
        sorted.swap(order);
        fresh = true;
        busy = false;
      }
    });
  }

  // Of no sample count, into the masks.
  PhGpuPipeline *pipelineFor(std::optional<PhGpuSampleCount> sampleCount) {
    auto &slot =
        pipelines[sampleCount ? static_cast<size_t>(*sampleCount) : kMarks];
    auto &shader = shaders[!sampleCount];
    if (slot)
      return slot.get();
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return nullptr;
    auto *device = gs->device();
    if (!shader) {
      auto made = device->newShader();
      if (!made->loadVertexBytecodeFromFile(
              sampleCount ? "exe://shader/gaussian_splat.vert.spv"
                          : "exe://shader/gaussian_splat_mark.vert.spv") ||
          !made->loadFragmentBytecodeFromFile(
              sampleCount ? "exe://shader/gaussian_splat.frag.spv"
                          : "exe://shader/gaussian_splat_mark.frag.spv"))
        return nullptr;
      // The mark shader reads no fog; Metal packs storage buffers right after
      // the uniform count.
      made->setVertexUniformBufferCount(sampleCount ? 2 : 1);
      made->setVertexStorageBufferCount(3);
      if (!made->create() || !made->isValid())
        return nullptr;
      shader = std::move(made);
    }
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleStrip;
    desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
    desc.sampleCount = sampleCount.value_or(PhGpuSampleCount::Count1);
    // Behind what is solid, but not hiding each other: they blend.
    desc.depthTestEnable = true;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    if (!sampleCount) {
      desc.depthWriteEnable = true;
      phLeaveMark(desc);
    }
    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return nullptr;
    slot = std::move(pipeline);
    return slot.get();
  }

  // Into the pass that is open.
  void draw(PhGpuCommandBuffer &commands, PhGpuPipeline &pipeline,
            const PhGaussianSplatResource::Draw &taken,
            const SplatUniform &uniform, const PhFogUniform *fog) {
    commands.bindGraphicsPipeline(pipeline);
    commands.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                       sizeof(uniform)));
    if (fog)
      commands.pushVertexUniformData(
          1, PhByteArray(reinterpret_cast<const uint8_t *>(fog), sizeof(*fog)));
    // No harmonics: the splats stand in, never read.
    PhGpuBuffer *buffers[3] = {taken.splats.get(),
                               taken.sh ? taken.sh.get() : taken.splats.get(),
                               order.get()};
    commands.bindVertexStorageBuffers(0, buffers);
    commands.draw(4, taken.count);
  }

  // The order into the GPU, a buffer as big as it needs.
  bool uploadOrder(const std::vector<uint32_t> &indices) {
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device() || indices.empty())
      return false;
    const auto bytes = static_cast<uint32_t>(indices.size() * 4);
    if (!order || orderCapacity < bytes) {
      if (order)
        order->destroy();
      order = gs->device()->newBuffer();
      order->setType(PhGpuBufferType::Storage);
      // Rewritten whole at each sort, while the last one's draws may be in
      // flight: a stream buffer gets a fresh backing each time.
      order->setUsage(PhGpuBufferUsage::Stream);
      order->setSize(bytes);
      if (!order->create()) {
        order.reset();
        orderCapacity = 0;
        return false;
      }
      orderCapacity = bytes;
    }
    return order->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()), bytes),
        0);
  }
};

PhGaussianSplatDraw3d::PhGaussianSplatDraw3d()
    : _impl(std::make_unique<Impl>()) {}

PhGaussianSplatDraw3d::~PhGaussianSplatDraw3d() { release(); }

void PhGaussianSplatDraw3d::draw(const PhRender3dContext &context,
                                 PhGaussianSplatResource &splats,
                                 const PhMatrix4f &model, const Style &style) {
  if (context.pass != PhRender3dPass::Transparent ||
      context.viewportWidth <= 0.0f || context.viewportHeight <= 0.0f)
    return;
  const PhGaussianSplatResource::Draw taken = splats.takeDraw(false);
  if (taken.count == 0 || !taken.centres)
    return;
  PhGpuPipeline *pipeline = _impl->pipelineFor(context.sampleCount);
  if (!pipeline)
    return;

  const PhMatrix4f mvp = context.viewProjection * model;
  // The way the camera looks, in the splats' space: from the near plane's
  // middle to the far plane's.
  const Eigen::Matrix4f inverse = mvp.toEigen().inverse();
  const auto unproject = [&](float z) {
    const Eigen::Vector4f p = inverse * Eigen::Vector4f(0.0f, 0.0f, z, 1.0f);
    return Eigen::Vector3f(p.head<3>() / p.w());
  };
  const PhVector3f away((unproject(1.0f) - unproject(0.0f)).normalized());
  const Eigen::Vector4f from4 =
      model.toEigen().inverse() *
      Eigen::Vector4f(context.cameraPosition.x(), context.cameraPosition.y(),
                      context.cameraPosition.z(), 1.0f);
  const PhVector3f from(from4.head<3>());

  // Prepared for other splats (or none yet): nothing this time.
  if (_impl->orderedFor != taken.centres || !_impl->order)
    return;
  _impl->lastAway = away;
  // A new order whenever the camera has turned or moved, on the sorter's
  // thread; it reaches the GPU in the next content phase.
  if (away.toEigen().dot(_impl->askedAway.toEigen()) < kTurned ||
      (from.toEigen() - _impl->askedFrom.toEigen()).norm() > kMoved) {
    std::lock_guard lock(_impl->mutex);
    _impl->request = Impl::Request{taken.centres, away};
    _impl->askedAway = away;
    _impl->askedFrom = from;
    _impl->wake.notify_one();
  }

  SplatUniform uniform{};
  std::memcpy(uniform.mvp, mvp.data(), sizeof(uniform.mvp));
  uniform.viewport[0] = context.viewportWidth;
  uniform.viewport[1] = context.viewportHeight;
  uniform.camera[0] = from.x();
  uniform.camera[1] = from.y();
  uniform.camera[2] = from.z();
  uniform.camera[3] = static_cast<float>(
      std::clamp(std::min(style.shDegree, taken.shDegree), 0, 3));
  uniform.params[0] = style.scale;
  uniform.params[1] = static_cast<float>(taken.shStride);
  std::memcpy(uniform.model, model.data(), sizeof(uniform.model));
  const PhFogUniform fog = context.fog ? *context.fog : PhFogUniform();
  _impl->draw(context.commandBuffer, *pipeline, taken, uniform, &fog);
}

void PhGaussianSplatDraw3d::drawMarks(const PhDepthRender3dContext &context,
                                      PhGaussianSplatResource &splats,
                                      const PhMatrix4f &model,
                                      const Style &style) {
  if (!context.mark || context.width <= 0.0f || context.height <= 0.0f)
    return;
  const PhGaussianSplatResource::Draw taken = splats.takeDraw(false);
  if (taken.count == 0 || !taken.centres ||
      _impl->orderedFor != taken.centres || !_impl->order)
    return;
  PhGpuPipeline *pipeline = _impl->pipelineFor(std::nullopt);
  if (!pipeline)
    return;
  SplatUniform uniform{};
  const PhMatrix4f mvp = context.viewProjection * model;
  std::memcpy(uniform.mvp, mvp.data(), sizeof(uniform.mvp));
  uniform.viewport[0] = context.width;
  uniform.viewport[1] = context.height;
  uniform.params[0] = style.scale;
  uniform.params[2] = static_cast<float>(context.mark->picture);
  uniform.params[3] = static_cast<float>(context.mark->thing);
  std::memcpy(uniform.model, model.data(), sizeof(uniform.model));
  _impl->draw(context.commandBuffer, *pipeline, taken, uniform, nullptr);
}

void PhGaussianSplatDraw3d::prepare(PhGaussianSplatResource &splats) {
  const PhGaussianSplatResource::Draw taken = splats.takeDraw(true);
  if (taken.count == 0 || !taken.centres)
    return;
  _impl->startSorter();
  if (_impl->orderedFor != taken.centres) {
    // New splats: sorted now for the way the camera last looked, so the
    // first picture of them is already right.
    std::vector<uint32_t> first;
    phSortBackToFront(*taken.centres, _impl->lastAway, first);
    if (!_impl->uploadOrder(first))
      return;
    _impl->orderedFor = taken.centres;
    _impl->askedAway = _impl->lastAway;
    std::lock_guard lock(_impl->mutex);
    _impl->fresh = false;
    return;
  }
  PhShowClock::waitUntil("the splats' order", [this] {
    std::lock_guard lock(_impl->mutex);
    return !_impl->request && !_impl->busy;
  });
  std::lock_guard lock(_impl->mutex);
  if (_impl->fresh && _impl->sortedFor == taken.centres) {
    _impl->uploadOrder(_impl->sorted);
    _impl->fresh = false;
  }
}

bool PhGaussianSplatDraw3d::waiting() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->request.has_value() || _impl->busy || _impl->fresh;
}

void PhGaussianSplatDraw3d::release() {
  if (_impl->sorter.joinable()) {
    _impl->sorter.request_stop();
    _impl->wake.notify_all();
    _impl->sorter.join();
  }
  _impl->request.reset();
  _impl->sortedFor.reset();
  _impl->fresh = false;
  if (_impl->order)
    _impl->order->destroy();
  _impl->order.reset();
  _impl->orderCapacity = 0;
  _impl->orderedFor.reset();
  for (auto &pipeline : _impl->pipelines)
    pipeline.reset();
  for (auto &shader : _impl->shaders)
    shader.reset();
}
