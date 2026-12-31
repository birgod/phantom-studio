#include "scene/3d/PhMeshBends3d.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuUploads.hpp"

#include <algorithm>
#include <mutex>
#include <vector>

namespace {

static_assert(sizeof(PhMesh3d::Vertex) == 48,
              "skinning.comp.hlsl reads vertices 48 bytes apart");

// The skinning shader, made once per device; null where it cannot be (no
// compute on the device, the shader missing). Dropped when the device is torn
// down, while it can still destroy it.
PhGpuComputePipeline *skinningPipeline(PhGpuServer &server,
                                       PhGpuDevice &device) {
  struct Cache {
    std::mutex mutex;
    void *madeOn = nullptr;
    PhGpuServer *teardownServer = nullptr;
    std::unique_ptr<PhGpuComputePipeline> pipeline;
    bool failed = false;
  };
  static Cache cache;
  std::lock_guard lock(cache.mutex);
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      std::lock_guard lock(cache.mutex);
      cache.pipeline.reset();
      cache.madeOn = nullptr;
      cache.teardownServer = nullptr;
      cache.failed = false;
    });
  }
  if (cache.madeOn != device.nativeDevice()) {
    cache.madeOn = device.nativeDevice();
    cache.pipeline.reset();
    cache.failed = false;
  }
  if (!cache.pipeline && !cache.failed) {
    cache.pipeline = device.newComputePipeline();
    PhGpuComputePipeline::Desc desc;
    desc.path = "exe://shader/skinning.comp.spv";
    desc.readOnlyStorageBuffers = 3;
    desc.readWriteStorageBuffers = 1;
    desc.uniformBuffers = 1;
    desc.threadsX = 64;
    if (!cache.pipeline || !cache.pipeline->create(desc)) {
      cache.pipeline.reset();
      cache.failed = true;
    }
  }
  return cache.pipeline.get();
}

PhByteArray bytesOf(const void *data, size_t size) {
  return PhByteArray(static_cast<const uint8_t *>(data), size);
}

} // namespace

struct PhMeshBends3d::Impl {
  struct Placed {
    Bend bend;
    uint32_t firstJoint = 0;
    uint32_t jointCount = 0;
  };
  std::vector<Joint> joints; // of all of them, one after the other
  std::vector<Placed> bends;
  // Written to, and kept until it is sent.
  std::vector<std::shared_ptr<PhGpuBuffer>> buffers;
  std::vector<PhMesh3dResource::View> views;

  void *madeOn = nullptr;
  std::unique_ptr<PhGpuUploads> uploads;
  std::unique_ptr<PhGpuBuffer> jointBuffer;

  // Null without one.
  PhGpuDevice *device() {
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    PhGpuDevice *device = server ? server->device() : nullptr;
    if (device && madeOn != device->nativeDevice()) {
      madeOn = device->nativeDevice();
      jointBuffer.reset();
      uploads = device->newUploads();
    }
    return device;
  }

  void clear() {
    joints.clear();
    bends.clear();
    buffers.clear();
    views.clear();
  }

  bool makeJoints(PhGpuDevice &device) {
    const size_t size = joints.size() * sizeof(Joint);
    if (!jointBuffer || jointBuffer->size() < size) {
      jointBuffer = device.newBuffer();
      jointBuffer->setType(PhGpuBufferType::Storage);
      jointBuffer->setUsage(PhGpuBufferUsage::Stream);
      jointBuffer->setSize(static_cast<uint32_t>(size + size / 2));
      if (!jointBuffer->create()) {
        jointBuffer.reset();
        return false;
      }
    }
    return uploads->add(
        *jointBuffer, {reinterpret_cast<const uint8_t *>(joints.data()), size});
  }

  void run(PhGpuCommandBuffer &commands, PhGpuComputePipeline &pipeline,
           const Placed &each) {
    PhGpuBuffer *const out[] = {each.bend.into.vertexBuffer()};
    if (!commands.beginComputePass(out))
      return;
    commands.bindComputePipeline(pipeline);
    PhGpuBuffer *const read[] = {each.bend.vertices.get(),
                                 each.bend.influences.get(), jointBuffer.get()};
    commands.bindComputeStorageBuffers(0, read);
    const uint32_t params[4] = {each.bend.vertexCount,
                                each.bend.byDualQuaternions ? 1u : 0u,
                                each.jointCount, each.firstJoint};
    commands.pushComputeUniformData(0, bytesOf(params, sizeof params));
    commands.dispatch((each.bend.vertexCount + 63) / 64);
    commands.endComputePass();
  }
};

PhMeshBends3d::PhMeshBends3d() : _impl(std::make_unique<Impl>()) {}
PhMeshBends3d::~PhMeshBends3d() = default;

bool PhMeshBends3d::upload(std::shared_ptr<PhGpuBuffer> buffer,
                           std::span<const uint8_t> data) {
  if (!buffer || !_impl->device())
    return false;
  // Twice into the same: each for what follows it.
  if (std::ranges::find(_impl->buffers, buffer) != _impl->buffers.end())
    send();
  if (!_impl->uploads->add(*buffer, data))
    return false;
  _impl->buffers.push_back(std::move(buffer));
  return true;
}

bool PhMeshBends3d::upload(const PhMesh3dResource::View &into,
                           std::span<const uint8_t> vertices) {
  PhGpuBuffer *buffer = into ? into.vertexBuffer() : nullptr;
  if (!buffer || !_impl->device())
    return false;
  if (std::ranges::any_of(_impl->views, [&](const auto &view) {
        return view.vertexBuffer() == buffer;
      }))
    send();
  if (!_impl->uploads->add(*buffer, vertices))
    return false;
  _impl->views.push_back(into);
  return true;
}

bool PhMeshBends3d::bend(Bend bend, std::span<const Joint> joints) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = _impl->device();
  if (!device || !skinningPipeline(*server, *device) || joints.empty() ||
      !bend.vertices || !bend.influences || !bend.into.vertexBuffer())
    return false;
  const auto first = static_cast<uint32_t>(_impl->joints.size());
  _impl->joints.insert(_impl->joints.end(), joints.begin(), joints.end());
  _impl->bends.push_back(
      {std::move(bend), first, static_cast<uint32_t>(joints.size())});
  return true;
}

void PhMeshBends3d::send() {
  Impl &impl = *_impl;
  if (impl.bends.empty() && impl.buffers.empty() && impl.views.empty())
    return;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = impl.device();
  auto *pipeline = device && !impl.bends.empty()
                       ? skinningPipeline(*server, *device)
                       : nullptr;
  const bool bends = pipeline && impl.makeJoints(*device);
  // ⚠️ Not locked here: the content phase already runs under the render lock
  // (PhSceneRuntime takes it around updateContent), which is not recursive.
  if (auto commands = device ? device->acquireCommandBuffer() : nullptr) {
    if (impl.uploads->send(*commands) && bends)
      for (const Impl::Placed &each : impl.bends)
        impl.run(*commands, *pipeline, each);
    commands->submit(false);
  }
  impl.clear();
}