#include "render/PhCopyPoses.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace {

constexpr uint32_t kThreads = 64;
constexpr uint32_t kRows = 48; // bytes of a joint as the draws read it

// As copy_poses.comp.hlsl reads it.
struct PlayEntry {
  uint32_t from = 0, to = 0;
  float between = 0.0f, weight = 0.0f;
};
static_assert(sizeof(PlayEntry) == 16);

struct Uniform {
  uint32_t counts[4];
};

PlayEntry entryOf(const PhBakedPoses &poses, const PhPosePlay &play) {
  PlayEntry entry;
  if (!(play.weight > 0.0f) || play.clip >= poses.clips.size())
    return entry;
  const PhBakedPoses::Clip &clip = poses.clips[play.clip];
  const double last = std::max(clip.frames, 1u) - 1;
  const double at = clip.length > 0.0
                        ? std::clamp(play.time / clip.length, 0.0, 1.0) * last
                        : 0.0;
  const auto before = static_cast<uint32_t>(std::isfinite(at) ? at : 0.0);
  entry.from = clip.first + before;
  entry.to = clip.first + std::min(before + 1, static_cast<uint32_t>(last));
  entry.between = static_cast<float>(at - before);
  entry.weight = play.weight;
  return entry;
}

struct PipelineCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuComputePipeline> pipeline;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuComputePipeline *pipelineOn(PhGpuServer &server, PhGpuDevice &device) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (cache.pipeline)
    return cache.pipeline.get();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.pipeline.reset();
      dropped.teardownServer = nullptr;
    });
  }
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/copy_poses.comp.spv";
  desc.readOnlyStorageBuffers = 3;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  cache.pipeline = std::move(made);
  return cache.pipeline.get();
}

template <typename T>
bool fill(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
          const std::vector<T> &values) {
  const size_t bytes = values.size() * sizeof(T);
  if (!buffer || buffer->size() < bytes) {
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(static_cast<uint32_t>(bytes));
    if (!made->create())
      return false;
    buffer = std::move(made);
  }
  return buffer->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(values.data()), bytes));
}

// How a vertex follows the joints, as poses.hlsli reads it.
std::array<uint32_t, 4> packed(const PhMesh3d::Influence &from,
                               uint32_t joints) {
  float weights[4];
  float total = 0.0f;
  for (int i = 0; i < 4; ++i) {
    weights[i] =
        from.joints[i] < joints ? std::max(from.weights[i], 0.0f) : 0.0f;
    total += weights[i];
  }
  // Rounded, they have to be 1 in all still: the largest has what is left.
  uint32_t parts[4]{};
  uint32_t left = 65535;
  int largest = 0;
  for (int i = 0; i < 4; ++i) {
    if (total > 0.0f)
      parts[i] =
          std::min(left, static_cast<uint32_t>(weights[i] / total * 65535.0f));
    left -= parts[i];
    if (weights[i] > weights[largest])
      largest = i;
  }
  parts[largest] += left;
  const auto joint = [&](int i) -> uint32_t {
    return from.joints[i] < joints ? from.joints[i] : 0;
  };
  return {joint(0) | joint(1) << 16, joint(2) | joint(3) << 16,
          parts[0] | parts[1] << 16, parts[2] | parts[3] << 16};
}

} // namespace

PhBakedPoses::Joint PhBakedPoses::Joint::of(const Eigen::Matrix4f &matrix) {
  const Eigen::Matrix3f all = matrix.topLeftCorner<3, 3>();
  // Its axes as near as they are to a turn. One that is mirrored is none: that
  // is left over, as is what is flat.
  Eigen::Matrix3f axes = Eigen::Matrix3f::Identity();
  const Eigen::Vector3f x = all.col(0);
  if (x.squaredNorm() > 1e-20f) {
    axes.col(0) = x.normalized();
    Eigen::Vector3f y = all.col(1) - axes.col(0) * axes.col(0).dot(all.col(1));
    if (!(y.squaredNorm() > 1e-20f))
      y = axes.col(0).unitOrthogonal();
    axes.col(1) = y.normalized();
    axes.col(2) = axes.col(0).cross(axes.col(1));
  }
  const Eigen::Quaternionf turn = Eigen::Quaternionf(axes).normalized();
  const Eigen::Matrix3f rest = turn.toRotationMatrix().transpose() * all;
  Joint joint;
  for (int i = 0; i < 4; ++i)
    joint.turn[i] = turn.coeffs()[i];
  for (int row = 0; row < 3; ++row) {
    joint.at[row] = matrix(row, 3);
    for (int column = 0; column < 3; ++column)
      joint.rest[row * 3 + column] = rest(row, column);
  }
  return joint;
}

struct PhCopyPoses::Impl {
  std::shared_ptr<const PhBakedPoses> poses;
  std::vector<PhPoseMix> mixes;
  bool isMade = false;
  uint64_t version = 0;
  // Of what the buffers that stay the same were filled.
  std::shared_ptr<const PhBakedPoses> uploaded;
  std::unique_ptr<PhGpuBuffer> frames;
  std::unique_ptr<PhGpuBuffer> binds;
  std::unique_ptr<PhGpuBuffer> plays;
  std::unique_ptr<PhGpuBuffer> placed;

  uint32_t jointsAt() const {
    return poses ? static_cast<uint32_t>(poses->influences.size()) * 16 : 0;
  }
  bool make(PhGpuServer &server, PhGpuDevice &device);
};

PhCopyPoses::PhCopyPoses() : _impl(std::make_unique<Impl>()) {}
PhCopyPoses::~PhCopyPoses() = default;

bool PhCopyPoses::Impl::make(PhGpuServer &server, PhGpuDevice &device) {
  const uint64_t bytes =
      jointsAt() + uint64_t(mixes.size()) * poses->joints * kRows;
  if (bytes > MostBytes)
    return false;
  PhGpuComputePipeline *pipeline = pipelineOn(server, device);
  if (!pipeline)
    return false;
  if (uploaded != poses) {
    uploaded.reset();
    std::vector<float> rows;
    rows.reserve(poses->binds.size() * 12);
    for (const PhMatrix4f &bind : poses->binds)
      for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 4; ++column)
          rows.push_back(bind(row, column));
    if (!fill(device, frames, poses->frames) || !fill(device, binds, rows))
      return false;
  }
  if (uploaded != poses || !placed || placed->size() < bytes) {
    // How the vertices follow is before the joints, and stays.
    std::vector<std::array<uint32_t, 4>> follow;
    follow.reserve(poses->influences.size());
    for (const PhMesh3d::Influence &each : poses->influences)
      follow.push_back(packed(each, poses->joints));
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(static_cast<uint32_t>(bytes));
    if (!made->create() || !made->update(PhByteArray(
                               reinterpret_cast<const uint8_t *>(follow.data()),
                               follow.size() * sizeof(follow.front()))))
      return false;
    placed = std::move(made);
    uploaded = poses;
  }
  std::vector<PlayEntry> entries;
  entries.reserve(mixes.size() * 4);
  for (const PhPoseMix &mix : mixes)
    for (const PhPosePlay &play : mix)
      entries.push_back(entryOf(*poses, play));
  if (!fill(device, plays, entries))
    return false;

  const auto commands = device.acquireCommandBuffer();
  PhGpuBuffer *const written[] = {placed.get()};
  // In place: how the vertices follow has to stay.
  if (!commands || !commands->beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {frames.get(), binds.get(), plays.get()};
  commands->bindComputePipeline(*pipeline);
  commands->bindComputeStorageBuffers(0, read);
  const auto count = static_cast<uint32_t>(mixes.size());
  const Uniform u{{count, poses->joints, jointsAt(), 0}};
  commands->pushComputeUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&u), sizeof(u)));
  commands->dispatch((count + kThreads - 1) / kThreads, poses->joints, 1);
  commands->endComputePass();
  return commands->submit(false);
}

bool PhCopyPoses::pose(std::shared_ptr<const PhBakedPoses> poses,
                       std::vector<PhPoseMix> mixes) {
  Impl &d = *_impl;
  if ((poses && !poses->isValid()) || mixes.empty())
    poses.reset();
  if (!poses)
    mixes.clear();
  if (d.poses == poses && d.mixes == mixes && (d.isMade || !poses))
    return true;
  d.poses = std::move(poses);
  d.mixes = std::move(mixes);
  d.isMade = false;
  ++d.version;
  if (!d.poses)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = server ? server->device() : nullptr;
  d.isMade = device && d.make(*server, *device);
  return d.isMade;
}

void PhCopyPoses::release() {
  Impl &d = *_impl;
  if (std::exchange(d.isMade, false))
    ++d.version;
  d.poses.reset();
  d.mixes.clear();
  d.uploaded.reset();
  d.frames.reset();
  d.binds.reset();
  d.plays.reset();
  d.placed.reset();
}

void PhCopyPoses::bendIn(PhMeshPlacements &placements) const {
  const Impl &d = *_impl;
  if (!d.isMade || placements.count > d.mixes.size())
    return;
  placements.poses = d.placed.get();
  placements.joints = d.poses->joints;
  placements.jointsAt = d.jointsAt();
}

uint64_t PhCopyPoses::version() const { return _impl->version; }

const std::shared_ptr<const PhBakedPoses> &PhCopyPoses::poses() const {
  return _impl->poses;
}

const PhPoseMix &PhCopyPoses::mixOf(uint32_t i) const {
  static const PhPoseMix kNone{};
  const Impl &d = *_impl;
  return i < d.mixes.size() ? d.mixes[i] : kNone;
}

std::vector<Eigen::Matrix4f> PhCopyPoses::paletteOf(uint32_t i) const {
  return _impl->poses ? paletteOf(*_impl->poses, mixOf(i))
                      : std::vector<Eigen::Matrix4f>();
}

// As copy_poses.comp.hlsl does.
std::vector<Eigen::Matrix4f> PhCopyPoses::paletteOf(const PhBakedPoses &poses,
                                                    const PhPoseMix &mix) {
  std::vector<Eigen::Matrix4f> palette(poses.joints,
                                       Eigen::Matrix4f::Identity());
  std::array<PlayEntry, 4> plays;
  for (size_t i = 0; i < 4; ++i)
    plays[i] = entryOf(poses, mix[i]);
  using Matrix = Eigen::Matrix<float, 3, 3, Eigen::RowMajor>;
  for (uint32_t joint = 0; joint < poses.joints; ++joint) {
    Eigen::Vector4f turn = Eigen::Vector4f::Zero();
    Eigen::Vector3f at = Eigen::Vector3f::Zero();
    Eigen::Matrix3f rest = Eigen::Matrix3f::Zero();
    float total = 0.0f;
    const auto add = [&](uint32_t frame, float say) {
      if (!(say > 0.0f))
        return;
      const PhBakedPoses::Joint &one =
          poses.frames[size_t(frame) * poses.joints + joint];
      const Eigen::Vector4f its(one.turn);
      turn += turn.dot(its) < 0.0f ? -say * its : say * its;
      at += say * Eigen::Vector3f(one.at);
      rest += say * Eigen::Map<const Matrix>(one.rest);
      total += say;
    };
    for (const PlayEntry &play : plays) {
      add(play.from, play.weight * (1.0f - play.between));
      add(play.to, play.weight * play.between);
    }
    if (!(total > 0.0f) || !(turn.squaredNorm() > 0.0f))
      continue;
    Eigen::Matrix4f pose = Eigen::Matrix4f::Identity();
    pose.topLeftCorner<3, 3>() =
        Eigen::Quaternionf(turn.normalized()).toRotationMatrix() * rest / total;
    pose.topRightCorner<3, 1>() = at / total;
    palette[joint] = pose * poses.binds[joint].toEigen();
  }
  return palette;
}

std::shared_ptr<PhMesh3d>
phBendMesh(const PhMesh3d &mesh,
           std::span<const PhMesh3d::Influence> influences,
           std::span<const Eigen::Matrix4f> palette) {
  const uint32_t count = mesh.vertexCount();
  const auto *in =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh.vertexData().data());
  std::vector<PhMesh3d::Vertex> out(in, in + count);
  for (size_t i = 0; i < std::min<size_t>(count, influences.size()); ++i) {
    const PhMesh3d::Influence &influence = influences[i];
    Eigen::Matrix4f blend = Eigen::Matrix4f::Zero();
    float total = 0.0f;
    for (int k = 0; k < 4; ++k) {
      const float weight = influence.weights[k];
      if (weight <= 0.0f || influence.joints[k] >= palette.size())
        continue;
      blend += weight * palette[influence.joints[k]];
      total += weight;
    }
    if (total <= 0.0f)
      continue; // follows no joint: stays as authored
    blend /= total;
    const Eigen::Vector3f at = in[i].position.toEigen();
    out[i].position = PhVector3f(Eigen::Vector3f(
        blend.topLeftCorner<3, 3>() * at + blend.topRightCorner<3, 1>()));
    Eigen::Vector3f n = blend.topLeftCorner<3, 3>() * in[i].normal.toEigen();
    if (n.squaredNorm() > 1e-20f)
      n.normalize();
    out[i].normal = PhVector3f(n);
  }
  auto bent = std::make_shared<PhMesh3d>();
  bent->setTopology(mesh.topology());
  bent->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                                  out.size() * sizeof(PhMesh3d::Vertex)),
                      count);
  if (mesh.indexCount() > 0)
    bent->setIndexData(mesh.indexData(), mesh.indexCount());
  for (const auto &part : mesh.subMeshes())
    bent->addSubMesh(part);
  bent->setSecondTexCoords(mesh.secondTexCoords());
  return bent;
}
