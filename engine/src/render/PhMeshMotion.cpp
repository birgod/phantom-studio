#include "render/PhMeshMotion.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"

#include <array>
#include <cstring>
#include <memory>

#include <Eigen/Dense>

namespace {

// Must match mesh_motion.vert.hlsl's MotionBlock.
struct Block {
  float now[16];
  float before[16];
  float metres[4];
  uint32_t copies[4];
};

// For the whole process. Dropped at device teardown, which it outlives.
struct Cache {
  struct Made {
    std::unique_ptr<PhGpuShader> shader;
    std::unique_ptr<PhGpuPipeline> pipeline;
  };
  std::array<std::array<Made, 3>, 2> all; // [PhMeshVertexLayout][Kind]
  PhGpuServer *teardownServer = nullptr;
};

enum Kind : uint8_t { One, Placed, Bent };

Cache &cache() {
  static Cache all;
  return all;
}

PhGpuPipeline *pipeline(Kind kind, PhMeshVertexLayout layout) {
  Cache &kept = cache();
  Cache::Made &made = kept.all[static_cast<size_t>(layout)][kind];
  if (made.pipeline && made.pipeline->isValid())
    return made.pipeline.get();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  if (kept.teardownServer != server) {
    kept.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      cache().all = {};
      cache().teardownServer = nullptr;
    });
  }

  auto shader = server->device()->newShader();
  if (!shader->loadVertexBytecodeFromFile(
          kind == Placed ? "exe://shader/mesh_motion_placed.vert.spv"
          : kind == Bent ? "exe://shader/mesh_motion_bent.vert.spv"
                         : "exe://shader/mesh_motion.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/mesh_motion.frag.spv"))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setVertexStorageBufferCount(kind == Placed ? 4 : 0);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats.push_back(PhMotionFormat);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  phTakeMeshVertices(desc, layout, {PhMeshVertexPart::Position});
  if (kind == Bent)
    phTakeMeshVertices(desc, layout, {PhMeshVertexPart::Position});
  auto pipeline = server->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  made.shader = std::move(shader);
  made.pipeline = std::move(pipeline);
  return made.pipeline.get();
}

} // namespace

bool PhMotionTrack::step(double time, double before, const PhMatrix4f &now) {
  if (!_isKnown || time < _time) {
    _isKnown = true;
    _hasPrevious = false;
  } else if (time > _time) {
    _previous = _now;
    _previousTime = _time;
    _hasPrevious = true;
  }
  _time = time;
  _now = now;
  // Not drawn at that moment: where it was then nobody knows.
  return _hasPrevious && _previousTime == before &&
         _previous.toEigen() != _now.toEigen();
}

struct PhPlacementTrack::Impl {
  // The copies at one moment.
  struct Kept {
    std::unique_ptr<PhGpuBuffer> buffer;
    std::unique_ptr<PhGpuBuffer> poses; // where they bend
    uint32_t joints = 0;
    uint32_t jointsAt = 0;
    uint32_t count = 0;
    uint64_t version = 0;
    uint32_t gone = 0;
    double time = 0.0;
    bool isThere = false;
  };
  Kept now;
  Kept previous;
  uint32_t shift = 0;

  static bool keep(PhGpuCommandBuffer &commands, const PhMeshPlacements &from,
                   uint64_t version, uint32_t gone, double time, Kept &into);
};

PhPlacementTrack::PhPlacementTrack() : _impl(std::make_unique<Impl>()) {}
PhPlacementTrack::~PhPlacementTrack() = default;

bool PhPlacementTrack::Impl::keep(PhGpuCommandBuffer &commands,
                                  const PhMeshPlacements &from,
                                  uint64_t version, uint32_t gone, double time,
                                  Kept &into) {
  into.isThere = false;
  const uint32_t bytes = from.count * PhMeshPlacements::Stride;
  if (!from || !from.buffer->isValid())
    return false;
  const auto copy = [&](const PhGpuBuffer &of, std::unique_ptr<PhGpuBuffer> &to,
                        uint32_t size) {
    if (!to || to->size() < size) {
      auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
      if (!server || !server->device())
        return false;
      auto made = server->device()->newBuffer();
      made->setType(PhGpuBufferType::Storage);
      made->setUsage(PhGpuBufferUsage::Dynamic);
      // With the room there is for more of them.
      made->setSize(of.size());
      if (!made->create())
        return false;
      to = std::move(made);
    }
    return commands.copyBuffer(of, *to, size);
  };
  if (!copy(*from.buffer, into.buffer, bytes))
    return false;
  into.joints = from.joints;
  into.jointsAt = from.jointsAt;
  if (from.joints == 0)
    into.poses.reset();
  else if (!copy(*from.poses, into.poses,
                 from.jointsAt + from.count * from.joints * 48))
    return false;
  into.count = from.count;
  into.version = version;
  into.gone = gone;
  into.time = time;
  into.isThere = true;
  return true;
}

bool PhPlacementTrack::step(PhGpuCommandBuffer &commands, double time,
                            double before, const PhMeshPlacements &now,
                            uint64_t version, uint32_t gone, uint32_t ring) {
  Impl &own = *_impl;
  if (own.now.isThere && time < own.now.time)
    own.now.isThere = own.previous.isThere = false;
  if (!own.now.isThere || time > own.now.time) {
    std::swap(own.previous, own.now);
    if (own.previous.isThere && own.previous.version == version) {
      // As they were: the same copy says both.
      std::swap(own.previous.buffer, own.now.buffer);
      std::swap(own.previous.poses, own.now.poses);
      own.now.joints = own.previous.joints;
      own.now.jointsAt = own.previous.jointsAt;
      own.now.count = own.previous.count;
      own.now.version = version;
      own.now.gone = gone;
      own.now.time = time;
      own.now.isThere = true;
      own.previous.isThere = false;
    } else if (!Impl::keep(commands, now, version, gone, time, own.now)) {
      return false;
    }
  }
  if (!own.previous.isThere || own.previous.time != before || !now)
    return false;
  own.shift = ring > 0 ? (own.now.gone + ring - own.previous.gone) % ring : 0;
  return true;
}

PhMeshPlacements PhPlacementTrack::previous() const {
  PhMeshPlacements placements;
  if (_impl->previous.isThere) {
    placements.buffer = _impl->previous.buffer.get();
    placements.count = _impl->previous.count;
    placements.poses = _impl->previous.poses.get();
    placements.joints = _impl->previous.joints;
    placements.jointsAt = _impl->previous.jointsAt;
  }
  return placements;
}

uint32_t PhPlacementTrack::shift() const { return _impl->shift; }

struct PhBendTrack::Impl {
  // The mesh at one moment.
  struct Kept {
    const PhMesh3dResource *of = nullptr;
    uint64_t version = 0;
    PhMesh3dResource::View view;
    // Of one that the GPU bends, into the same vertices every time.
    std::unique_ptr<PhGpuBuffer> copy;
    double time = 0.0;
    bool isThere = false;

    bool isOf(const PhMesh3dResource &mesh) const {
      return isThere && of == &mesh && version == mesh.version();
    }
  };
  Kept now;
  Kept previous;
  bool isBent = false;

  static void keep(PhGpuCommandBuffer &commands, const PhMesh3dResource &mesh,
                   double time, Kept &into);
  // Whether each vertex of one is that of the other elsewhere.
  static bool isAlike(const PhMesh3dResource::View &a,
                      const PhMesh3dResource::View &b);
};

PhBendTrack::PhBendTrack() : _impl(std::make_unique<Impl>()) {}
PhBendTrack::~PhBendTrack() = default;

void PhBendTrack::Impl::keep(PhGpuCommandBuffer &commands,
                             const PhMesh3dResource &mesh, double time,
                             Kept &into) {
  into.of = &mesh;
  into.version = mesh.version();
  into.time = time;
  into.isThere = true;
  into.view = {};
  // One of a file does not bend, and what is held here could not be let go.
  if (mesh.canReleaseContent() || mesh.needsOwnerContent())
    return;
  const PhMesh3dResource::View view = mesh.view();
  if (view.isGpuWritten()) {
    const PhGpuBuffer *const from = view.vertexBuffer();
    if (!from || !from->isValid())
      return;
    if (!into.copy || into.copy->size() != from->size()) {
      into.copy.reset();
      auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
      if (!server || !server->device())
        return;
      auto made = server->device()->newBuffer();
      made->setType(PhGpuBufferType::Vertex);
      made->setUsage(PhGpuBufferUsage::Static);
      made->setSize(from->size());
      if (!made->create())
        return;
      into.copy = std::move(made);
    }
    if (!commands.copyBuffer(*from, *into.copy, from->size()))
      return;
  }
  into.view = view;
}

bool PhBendTrack::Impl::isAlike(const PhMesh3dResource::View &a,
                                const PhMesh3dResource::View &b) {
  if (!a || !b)
    return false;
  const PhMesh3d &one = a.mesh(), &other = b.mesh();
  if (&one == &other)
    return true;
  const PhByteArray &first = one.indexData(), &second = other.indexData();
  return one.vertexCount() == other.vertexCount() &&
         one.topology() == other.topology() && first.size() == second.size() &&
         (first.empty() ||
          std::memcmp(first.data(), second.data(), first.size()) == 0) &&
         a.vertexLayout() == b.vertexLayout();
}

bool PhBendTrack::step(PhGpuCommandBuffer &commands, double time, double before,
                       const PhMesh3dResource *now) {
  Impl &own = *_impl;
  if (!now || (own.now.isThere && time < own.now.time)) {
    own.now.isThere = own.previous.isThere = own.isBent = false;
    own.now.view = own.previous.view = {};
    if (!now)
      return false;
  }
  if (!own.now.isThere || time > own.now.time) {
    own.isBent = false;
    if (own.now.isOf(*now)) {
      // As it was: the same one says both.
      own.now.time = time;
      own.previous.isThere = false;
      own.previous.view = {};
    } else {
      std::swap(own.previous, own.now);
      Impl::keep(commands, *now, time, own.now);
      own.isBent = own.previous.isThere && own.previous.of == now &&
                   Impl::isAlike(own.previous.view, own.now.view);
    }
  }
  return own.isBent && own.previous.time == before;
}

PhGpuBuffer *PhBendTrack::previous() const {
  const Impl::Kept &kept = _impl->previous;
  if (!kept.isThere || !kept.view)
    return nullptr;
  return kept.view.isGpuWritten() ? kept.copy.get() : kept.view.vertexBuffer();
}

namespace {

void drawMotion(PhGpuCommandBuffer &commands,
                const PhMesh3dResource::View &mesh, const PhMotionView &view,
                const PhMatrix4f &model, const PhMatrix4f &previousModel,
                const PhMeshPlacements *placements,
                const PhPlacementTrack *track, PhGpuBuffer *previousVertices,
                const PhMeshCut &cut) {
  if (!mesh || mesh.mesh().topology() != PhMesh3d::Topology::Triangles)
    return;
  auto *vertices = mesh.vertexBuffer();
  auto *indices = mesh.indexBuffer();
  PhGpuPipeline *drawing = vertices && indices
                               ? pipeline(placements         ? Placed
                                          : previousVertices ? Bent
                                                             : One,
                                          mesh.vertexLayout())
                               : nullptr;
  if (!drawing)
    return;

  Block block{};
  const PhMatrix4f now = view.viewProjection * model;
  const PhMatrix4f before = view.previous * previousModel;
  std::memcpy(block.now, now.data(), sizeof(block.now));
  std::memcpy(block.before, before.data(), sizeof(block.before));
  const Eigen::Vector3f ahead = view.ahead.toEigen();
  Eigen::RowVector4f metres;
  metres << ahead.transpose(), -ahead.dot(view.eye.toEigen());
  metres = metres * model.toEigen();
  for (int i = 0; i < 4; ++i)
    block.metres[i] = metres[i];

  commands.bindGraphicsPipeline(*drawing);
  commands.bindVertexBuffer(0, *vertices, 0);
  if (previousVertices && !placements)
    commands.bindVertexBuffer(1, *previousVertices, 0);
  commands.bindIndexBuffer(*indices, 0, false);
  uint32_t count = 1;
  if (placements) {
    const PhMeshPlacements previous = track->previous();
    if (!*placements || !previous)
      return;
    count = placements->count;
    block.copies[0] = track->shift();
    block.copies[1] = previous.count;
    // Bent otherwise a moment ago, they came from nowhere: as they bend now.
    const bool isAlike = previous.joints == placements->joints &&
                         previous.jointsAt == placements->jointsAt;
    block.copies[2] = placements->joints;
    block.copies[3] = placements->jointsAt;
    PhGpuBuffer *const all[] = {
        placements->buffer, previous.buffer, placements->boundPoses(),
        isAlike ? previous.boundPoses() : placements->boundPoses()};
    commands.bindVertexStorageBuffers(0, all);
  }
  commands.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  const auto &subMeshes = mesh.mesh().subMeshes();
  const auto draw = [&](size_t subMesh, uint32_t firstIndex,
                        uint32_t indexCount, int32_t vertexOffset) {
    cut.each(subMesh, firstIndex, indexCount,
             [&](uint32_t first, uint32_t indices) {
               commands.drawIndexed(indices, count, first, vertexOffset, 0);
             });
  };
  if (subMeshes.empty())
    draw(0, 0, mesh.mesh().indexCount(), 0);
  for (size_t i = 0; i < subMeshes.size(); ++i)
    draw(i, subMeshes[i].firstIndex, subMeshes[i].indexCount,
         subMeshes[i].vertexOffset);
}

} // namespace

void phDrawMeshMotion(PhGpuCommandBuffer &commands,
                      const PhMesh3dResource::View &mesh,
                      const PhMotionView &view, const PhMatrix4f &model,
                      const PhMatrix4f &previousModel,
                      PhGpuBuffer *previousVertices, const PhMeshCut &cut) {
  if (!cut.isNothing())
    drawMotion(commands, mesh, view, model, previousModel, nullptr, nullptr,
               previousVertices, cut);
}

void phDrawMeshMotion(PhGpuCommandBuffer &commands,
                      const PhMesh3dResource::View &mesh,
                      const PhMotionView &view,
                      const PhMeshPlacements &placements,
                      const PhPlacementTrack &track) {
  drawMotion(commands, mesh, view, PhMatrix4f::Identity(),
             PhMatrix4f::Identity(), &placements, &track, nullptr, {});
}
