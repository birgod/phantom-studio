#include "render/PhMeshCopies.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "render/PhGpuSort.hpp"
#include "render/PhSight.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <utility>

static_assert(sizeof(PhMeshCopy) == PhMeshPlacements::Stride);

namespace {

constexpr uint32_t kThreads = 64;

struct PlaceUniform {
  float node[16];
  float source[16];
  uint32_t counts[4];
  uint32_t how[4];
  bool operator==(const PlaceUniform &) const = default;
};
static_assert(sizeof(PlaceUniform) == 160);

struct KeysUniform {
  float eye[4];
  uint32_t range[4];
  bool operator==(const KeysUniform &) const = default;
};
static_assert(sizeof(KeysUniform) == 32);

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

// The pipelines, for the whole process. Dropped at device teardown, which this
// outlives.
enum Program { PlaceAsTheyAre, PlaceOnMesh, PlaceOnPoints, Keys, Programs };

struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, Programs> pipelines;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

PhGpuComputePipeline *pipelineOf(PhGpuDevice &device, Program program) {
  struct Shader {
    const char *path;
    uint32_t reads;
  };
  static constexpr Shader kShaders[Programs] = {
      {"exe://shader/mesh_copies.comp.spv", 1},
      {"exe://shader/mesh_copies_mesh.comp.spv", 3},
      {"exe://shader/mesh_copies_points.comp.spv", 2},
      {"exe://shader/mesh_copies_keys.comp.spv", 1}};
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.pipelines[program];
  if (slot)
    return slot.get();
  auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.pipelines = {};
      dropped.teardownServer = nullptr;
    });
  }
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = kShaders[program].path;
  desc.readOnlyStorageBuffers = kShaders[program].reads;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

// At least so large. What grows gets half as much again, so that a cloud with
// a few points more every frame does not make a buffer every frame.
bool ensureStorage(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
                   uint64_t bytes) {
  if (buffer && buffer->size() >= bytes)
    return true;
  constexpr uint64_t kMost =
      uint64_t(PhMeshCopySettings::MostCopies) * PhMeshPlacements::Stride;
  const uint64_t size =
      buffer ? std::max(bytes, std::min(bytes * 3 / 2, kMost)) : bytes;
  auto made = device.newBuffer();
  made->setType(PhGpuBufferType::Storage);
  made->setSize(static_cast<uint32_t>(size));
  if (!made->create())
    return false;
  buffer = std::move(made);
  return true;
}

} // namespace

bool PhMeshCopies::Source::isReady() const {
  switch (kind) {
  case Kind::None:
    return true;
  case Kind::Mesh:
    return vertices && triangles && count > 0;
  case Kind::Points:
    return points && count > 0;
  }
  return false;
}

struct PhMeshCopies::Impl {
  std::vector<PhMeshCopy> copies;
  bool uploaded = false;
  std::unique_ptr<PhGpuBuffer> given;
  std::unique_ptr<PhGpuBuffer> placed;
  std::unique_ptr<PhGpuBuffer> order;
  uint32_t count = 0;
  uint64_t version = 0;

  // What they were last placed and sorted for.
  struct Placed {
    PlaceUniform uniform;
    Source::Kind kind;
    PhGpuBuffer *from;
    uint64_t version;
    bool operator==(const Placed &) const = default;
  };
  std::optional<Placed> placedFor;
  std::optional<KeysUniform> sortedFor;
};

PhMeshCopies::PhMeshCopies() : _impl(std::make_unique<Impl>()) {}
PhMeshCopies::~PhMeshCopies() = default;

void PhMeshCopies::setCopies(std::vector<PhMeshCopy> copies) {
  _impl->copies = std::move(copies);
  _impl->uploaded = false;
}

const std::vector<PhMeshCopy> &PhMeshCopies::copies() const {
  return _impl->copies;
}

bool PhMeshCopies::place(const PhMatrix4f &node, uint32_t count,
                         const Source &source) {
  Impl &d = *_impl;
  count = std::min(count, static_cast<uint32_t>(d.copies.size()));
  if (count == 0 || !source.isReady()) {
    if (std::exchange(d.count, 0) != 0)
      ++d.version;
    d.placedFor.reset();
    d.sortedFor.reset();
    return true;
  }

  Impl::Placed wanted{};
  wanted.kind = source.kind;
  wanted.from =
      source.kind == Source::Kind::Mesh ? source.vertices : source.points;
  wanted.version = source.version;
  PlaceUniform &u = wanted.uniform;
  std::memcpy(u.node, node.data(), sizeof(u.node));
  std::memcpy(u.source, source.matrix.data(), sizeof(u.source));
  u.counts[0] = count;
  u.counts[1] = source.count;
  u.counts[2] = std::max(source.stride, 1u);
  u.counts[3] = source.seed;
  u.how[0] = source.colored ? 1 : 0;
  u.how[1] = source.upright ? 1 : 0;
  u.how[2] = source.layout == PhPointLayout::Full ? 1 : 0;
  // Held still, they stay: a shadow of them need not be drawn again.
  if (d.uploaded && d.placedFor == wanted)
    return true;

  d.placedFor.reset();
  d.sortedFor.reset();
  // Until they are placed anew nothing is drawn: the old ones may be more than
  // the buffer to come has room for.
  d.count = 0;
  ++d.version;
  PhGpuDevice *device = gpuDevice();
  if (!device)
    return false;
  const uint64_t all = d.copies.size() * sizeof(PhMeshCopy);
  if (!d.uploaded) {
    if (!ensureStorage(*device, d.given, all) ||
        !d.given->update(
            PhByteArray(reinterpret_cast<const uint8_t *>(d.copies.data()),
                        static_cast<size_t>(all))))
      return false;
    d.uploaded = true;
  }
  const Program program = source.kind == Source::Kind::Mesh ? PlaceOnMesh
                          : source.kind == Source::Kind::Points
                              ? PlaceOnPoints
                              : PlaceAsTheyAre;
  PhGpuComputePipeline *pipeline = pipelineOf(*device, program);
  if (!pipeline || !ensureStorage(*device, d.placed,
                                  uint64_t(count) * PhMeshPlacements::Stride))
    return false;
  const auto commands = device->acquireCommandBuffer();
  PhGpuBuffer *const written[] = {d.placed.get()};
  if (!commands || !commands->beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {
      d.given.get(), program == PlaceOnMesh ? source.vertices : source.points,
      source.triangles};
  commands->bindComputePipeline(*pipeline);
  commands->bindComputeStorageBuffers(
      0, std::span(read, pipeline->desc().readOnlyStorageBuffers));
  commands->pushComputeUniformData(0, bytesOf(u));
  commands->dispatch((count + kThreads - 1) / kThreads);
  commands->endComputePass();
  if (!commands->submit(false))
    return false;
  d.count = count;
  d.placedFor = wanted;
  return true;
}

bool PhMeshCopies::sort(PhGpuCommandBuffer &commands,
                        const PhMatrix4f &viewProjection,
                        const PhVector3f &cameraPosition) {
  Impl &d = *_impl;
  if (d.count == 0)
    return true;
  KeysUniform u{};
  PhSight(viewProjection).write(u.eye, cameraPosition);
  u.range[0] = d.count;
  if (d.sortedFor == u)
    return true;
  d.sortedFor.reset();
  PhGpuDevice *device = gpuDevice();
  PhGpuComputePipeline *pipeline = device ? pipelineOf(*device, Keys) : nullptr;
  if (!pipeline ||
      !ensureStorage(*device, d.order, uint64_t(d.count) * PhGpuSort::PairSize))
    return false;
  // In place, though the last view's draws may still read it: they come
  // before in the queue.
  PhGpuBuffer *const written[] = {d.order.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {d.placed.get()};
  commands.bindComputePipeline(*pipeline);
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, bytesOf(u));
  commands.dispatch((d.count + kThreads - 1) / kThreads);
  commands.endComputePass();
  if (!PhGpuSort::sort(commands, *d.order, d.count))
    return false;
  d.sortedFor = u;
  return true;
}

PhMeshPlacements PhMeshCopies::placements() const {
  PhMeshPlacements placements;
  if (_impl->count > 0) {
    placements.buffer = _impl->placed.get();
    placements.count = _impl->count;
    placements.order = _impl->sortedFor ? _impl->order.get() : nullptr;
  }
  return placements;
}

uint64_t PhMeshCopies::version() const { return _impl->version; }

std::vector<PhMeshCopy> PhMeshCopies::read() const {
  std::vector<PhMeshCopy> copies;
  std::vector<uint8_t> bytes;
  if (_impl->count == 0 || !_impl->placed || !_impl->placed->read(bytes))
    return copies;
  copies.resize(_impl->count);
  std::memcpy(copies.data(), bytes.data(), copies.size() * sizeof(PhMeshCopy));
  return copies;
}

void PhMeshCopies::release() {
  if (std::exchange(_impl->count, 0) != 0)
    ++_impl->version;
  _impl->given.reset();
  _impl->placed.reset();
  _impl->order.reset();
  _impl->uploaded = false;
  _impl->placedFor.reset();
  _impl->sortedFor.reset();
}
