#include "render/PhVolumeSolver.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "render/PhParticleEntries.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <numbers>
#include <utility>

#include <Eigen/Geometry>

namespace {

constexpr auto kCarried = PhGpuTextureFormat::RGBA16F;
// Halves would leave a hundredth of the flow unsolved.
constexpr auto kSolved = PhGpuTextureFormat::R32F;
constexpr uint32_t kLeastCells = 4;
// volume_cells.hlsli's.
constexpr uint32_t kSmokeBlock = 4;
constexpr uint32_t kAirBlock = 8;

PhGpuTextureUsage usage() {
  return PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ComputeStorageWrite;
}

// volume_solver.comp.hlsl's.
struct VolumeUniform {
  uint32_t flowCells[3];
  uint32_t ratio;
  float cellSize;
  float timeStep;
  uint32_t isClosed;
  uint32_t sourceCount;
  float up[3];
  float lift;
  float weight;
  float flowKept;
  float heatKept;
  float smokeKept;
  uint32_t forceCount;
  uint32_t colliderCount;
  float part;
  float pace;
  float swirl;
  float turbulence;
  float turbulenceSize;
  float turbulenceSpeed;
  float now;
  uint32_t isSharp;
  uint32_t isSparse;
  float unused;
};
static_assert(sizeof(VolumeUniform) == 112);

struct SourceUniform {
  float rows[3][4];
  float halfSize[3];
  float shape;
  float color[3];
  float softness;
  float velocity[3];
  float grip;
  float smoke;
  float heat;
  float field;
  float along;
};
static_assert(sizeof(SourceUniform) == 112);
using SourcesUniform = std::array<SourceUniform, PhVolumeSolver::MaxSources>;
// What SDL lets a shader see of one block.
static_assert(sizeof(SourcesUniform) <= 4096);

struct LettingUniform {
  float color[3];
  float smoke;
  float velocity[3];
  float grip;
  float heat;
  float unused[3];
};
static_assert(sizeof(LettingUniform) == 48);

// volume_scatter.comp.hlsl's.
struct ScatterUniform {
  float toBox[16];
  uint32_t flowCells[3];
  uint32_t ratio;
  float cellSize;
  float reach;
  float softness;
  float along;
  uint32_t count;
  uint32_t stride;
  uint32_t triangles;
  uint32_t layout;
  uint32_t mark;
  uint32_t unused[3];
};
static_assert(sizeof(ScatterUniform) == 128);
struct ScatterClearUniform {
  uint32_t smokeSize;
  uint32_t flowSize;
  uint32_t across;
  uint32_t unused;
};
constexpr uint32_t kScatterThreads = 64;
// volume_blocks.comp.hlsl's.
struct WantedUniform {
  enum Way : uint32_t { Carried, Beside, AsItIs };
  uint32_t way;
  uint32_t markMask;
  uint32_t hasShapes;
  uint32_t unused;
};
// Of the balls that reach a place on a surface, on average: enough for there to
// be no gaps.
constexpr float kBallsDeep = 8.0f;

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

void put(float (&to)[3], const PhVector3f &from) {
  to[0] = from.x();
  to[1] = from.y();
  to[2] = from.z();
}

enum Stage : size_t {
  Clear,
  Solid,
  Spin,
  Flow,
  Gain,
  Pressure,
  Project,
  Smoke,
  FlowAhead,
  SmokeAhead,
  FlowIn,
  SmokeIn,
  BlocksWipe,
  BlocksWipeMarks,
  BlocksReach,
  BlocksContents,
  BlocksAir,
  BlocksSmoke,
  BlocksFinish,
  Gaps,
  ScatterClear,
  ScatterPoints,
  ScatterSurface,
  StageCount
};

// Cells along each side of a group.
constexpr uint32_t threadsOf(Stage stage) {
  return stage == Pressure ? 8 : stage == BlocksFinish ? 1 : 4;
}

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, StageCount> stages;
  std::unique_ptr<PhGpuSampler> between, exact;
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

bool ensure(PipelineCache &cache) {
  std::lock_guard lock(cache.mutex);
  if (cache.stages.back())
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      auto &dropped = pipelineCache();
      std::lock_guard dropping(dropped.mutex);
      for (auto &stage : dropped.stages)
        stage.reset();
      dropped.between.reset();
      dropped.exact.reset();
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuDevice &device = *server->device();
  cache.between = makeSampler(device, PhGpuSamplerFilter::Linear);
  cache.exact = makeSampler(device, PhGpuSamplerFilter::Nearest);
  if (!cache.between || !cache.exact)
    return false;
  struct Made {
    const char *path;
    uint32_t samplers, buffers, textures, uniforms;
    uint32_t writtenBuffers = 0;
  };
  constexpr std::array<Made, StageCount> kMade = {{
      {"exe://shader/volume_clear.comp.spv", 0, 0, 3, 1},
      {"exe://shader/volume_solid.comp.spv", 0, 2, 1, 1},
      {"exe://shader/volume_spin.comp.spv", 1, 1, 1, 1},
      {"exe://shader/volume_flow.comp.spv", 5, 3, 1, 2},
      {"exe://shader/volume_gain.comp.spv", 2, 1, 1, 1},
      {"exe://shader/volume_pressure.comp.spv", 3, 1, 1, 2},
      {"exe://shader/volume_project.comp.spv", 3, 1, 1, 1},
      {"exe://shader/volume_smoke.comp.spv", 4, 3, 1, 2, 1},
      {"exe://shader/volume_flow_ahead.comp.spv", 1, 1, 1, 1},
      {"exe://shader/volume_smoke_ahead.comp.spv", 2, 1, 1, 1, 1},
      {"exe://shader/volume_flow_in.comp.spv", 2, 2, 1, 2},
      {"exe://shader/volume_smoke_in.comp.spv", 2, 2, 1, 2, 1},
      {"exe://shader/volume_blocks_wipe.comp.spv", 0, 0, 0, 1, 6},
      {"exe://shader/volume_blocks_wipe_marks.comp.spv", 0, 0, 0, 1, 1},
      {"exe://shader/volume_blocks_reach.comp.spv", 1, 0, 0, 1, 1},
      {"exe://shader/volume_blocks_contents.comp.spv", 0, 4, 0, 3, 1},
      {"exe://shader/volume_blocks_air.comp.spv", 0, 1, 0, 1, 3},
      {"exe://shader/volume_blocks_smoke.comp.spv", 0, 4, 0, 3, 3},
      {"exe://shader/volume_blocks_finish.comp.spv", 0, 0, 0, 1, 3},
      {"exe://shader/volume_gaps.comp.spv", 0, 2, 1, 1},
      {"exe://shader/volume_scatter_clear.comp.spv", 0, 0, 0, 1, 2},
      {"exe://shader/volume_scatter_points.comp.spv", 0, 1, 0, 1, 3},
      {"exe://shader/volume_scatter_surface.comp.spv", 0, 2, 0, 1, 3},
  }};
  for (size_t i = 0; i < StageCount; ++i) {
    PhGpuComputePipeline::Desc desc;
    desc.path = kMade[i].path;
    desc.samplers = kMade[i].samplers;
    desc.readOnlyStorageBuffers = kMade[i].buffers;
    desc.readWriteStorageTextures = kMade[i].textures;
    desc.readWriteStorageBuffers = kMade[i].writtenBuffers;
    desc.uniformBuffers = kMade[i].uniforms;
    if (i >= ScatterClear)
      desc.threadsX = kScatterThreads;
    else
      desc.threadsX = desc.threadsY = desc.threadsZ = threadsOf(Stage(i));
    auto made = device.newComputePipeline();
    if (!made->create(desc))
      return false;
    cache.stages[i] = std::move(made);
  }
  return true;
}

// Two that take turns: one is read while the other is written.
struct Turns {
  std::array<std::unique_ptr<PhGpuTexture>, 2> textures;
  size_t current = 0;
  PhGpuTexture &now() const { return *textures[current]; }
  PhGpuTexture &next() const { return *textures[1 - current]; }
  void turn() { current = 1 - current; }
};

std::unique_ptr<PhGpuTexture> makeGrid(PhGpuDevice &device,
                                       PhGpuTextureFormat format,
                                       const std::array<uint32_t, 3> &cells,
                                       uint32_t more = 0) {
  auto texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture3D);
  texture->setFormat(format);
  texture->setSize(cells[0] + more, cells[1] + more, cells[2] + more);
  texture->setUsage(usage());
  if (!texture->create())
    return nullptr;
  return texture;
}

std::vector<PhVolumeSolver::Cell> readCells(PhGpuTexture *texture) {
  std::vector<PhVolumeSolver::Cell> cells;
  PhGpuDevice *device = gpuDevice();
  if (!texture || !device)
    return cells;
  std::vector<std::array<uint16_t, 4>> halves(
      size_t{texture->width()} * texture->height() * texture->depthOrLayers());
  auto commands = device->acquireCommandBuffer();
  if (!commands || !texture->download(*commands, halves.data()))
    return cells;
  cells.reserve(halves.size());
  for (const auto &half : halves)
    cells.push_back({phHalfToFloat(half[0]), phHalfToFloat(half[1]),
                     phHalfToFloat(half[2]), phHalfToFloat(half[3])});
  return cells;
}

} // namespace

struct PhVolumeSolver::Impl {
  Settings settings;
  Grid grid = gridOf(settings);
  // Steps since it began: those that are done, or were let go of, and those
  // that are to be.
  uint64_t done = 0;
  uint64_t goal = 0;
  // The textures hold something, rather than whatever the memory did.
  bool isBegun = false;

  Turns flow, smoke, pressure;
  std::unique_ptr<PhGpuTexture> gain, solid, spin;
  // What is only taken along, for Settings::sharp alone.
  std::unique_ptr<PhGpuTexture> flowAhead, smokeAhead;
  bool isAheadNew = false; // and holds whatever the memory did
  // How much of each cell is in the scattered source at hand, for those alone.
  std::unique_ptr<PhGpuBuffer> smokeShares, flowShares;

  using Force = PhParticleSystem::Force;
  using Collider = PhParticleSystem::Collider;
  std::vector<Force> forces, lastForces;
  std::vector<Collider> colliders, lastColliders;
  // In seconds: when these are where they are, and when the last ones were.
  double moment = 0.0;
  double lastMoment = 0.0;
  std::unique_ptr<PhGpuBuffer> forceBuffer, colliderBuffer;
  PhFieldBuffer fields; // of the meshes among both
  uint32_t forceCount = 0;
  uint32_t colliderCount = 0;
  // `solid` says there is nothing.
  bool isSolidClear = false;

  // What there is in each block, and the lists of those that are worked out:
  // volume_blocks.comp.hlsl.
  struct Blocks {
    // Where there is some of what is in each of the smoke's textures.
    std::array<std::unique_ptr<PhGpuBuffer>, 2> filled;
    std::unique_ptr<PhGpuBuffer> ahead;
    std::unique_ptr<PhGpuBuffer> reaches, contents, ages, marks, counter;
    std::unique_ptr<PhGpuBuffer> air, smoke;             // lists
    std::unique_ptr<PhGpuBuffer> airGroups, smokeGroups; // arguments
    std::unique_ptr<PhGpuTexture> gaps;
  };
  Blocks blocks;
  std::array<uint32_t, 3> smokeBlocks() const {
    return inBlocks(kSmokeBlock - 1, kSmokeBlock);
  }
  std::array<uint32_t, 3> airBlocks() const {
    return inBlocks(kAirBlock, kAirBlock);
  }
  std::array<uint32_t, 3> inBlocks(uint32_t more, uint32_t each) const {
    return {(grid.flow[0] + more) / each, (grid.flow[1] + more) / each,
            (grid.flow[2] + more) / each};
  }

  bool ensureTextures(PhGpuDevice &device);
  bool ensureBlocks(PhGpuDevice &device);
  bool ensureAhead(PhGpuDevice &device);
  bool ensureShares(PhGpuDevice &device);
  // False when the GPU would not.
  // `mark`: the source's bit, of those that are scattered.
  bool scatter(PhGpuCommandBuffer &commands, const Source &source,
               uint32_t mark) const;
  bool upload(PhGpuDevice &device, std::span<const Source> sources);
  // Of the way from the last places to these, once `step` is done.
  float partAt(uint64_t step) const {
    const double passed = moment - lastMoment;
    return passed > 1e-9
               ? float(std::clamp((double(step) * Step - lastMoment) / passed,
                                  0.0, 1.0))
               : 1.0f;
  }
  // The last places are those at the last step done.
  void leave();
  VolumeUniform uniform(size_t sourceCount) const;
};

namespace {

template <typename T>
bool fill(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
          const std::vector<T> &entries, size_t most) {
  if (!buffer) {
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    // Rewritten whole while the last steps may be in flight.
    made->setUsage(PhGpuBufferUsage::Stream);
    made->setSize(uint32_t(most * sizeof(T)));
    if (!made->create())
      return false;
    buffer = std::move(made);
  }
  return entries.empty() ||
         buffer->update(
             PhByteArray(reinterpret_cast<const uint8_t *>(entries.data()),
                         entries.size() * sizeof(T)));
}

template <typename T>
void leaveAt(std::vector<T> &last, std::vector<T> now, float part) {
  for (T &each : now) {
    const Eigen::Matrix4f before = phPlaceBefore(last, each);
    each.matrix.toEigen() =
        Eigen::Matrix4f(before + part * (each.matrix.toEigen() - before));
  }
  last = std::move(now);
}

} // namespace

bool PhVolumeSolver::Impl::upload(PhGpuDevice &device,
                                  std::span<const Source> sources) {
  std::vector<std::shared_ptr<const PhDistanceField>> filled;
  for (const Source &source : sources)
    if (source.shape == Source::Shape::Field)
      filled.push_back(source.field);
  phHoldFields(fields, colliders, forces, std::move(filled));
  std::vector<PhForceEntry> pulls;
  for (const Force &force : forces)
    if (const auto entry =
            phEntryOf(force, phPlaceBefore(lastForces, force), fields))
      pulls.push_back(*entry);
  std::vector<PhColliderEntry> meets;
  for (const Collider &collider : colliders)
    if (const auto entry =
            phEntryOf(collider, phPlaceBefore(lastColliders, collider), fields))
      meets.push_back(*entry);
  forceCount = uint32_t(pulls.size());
  colliderCount = uint32_t(meets.size());
  return fields.upload(device) &&
         fill(device, forceBuffer, pulls, PhParticleSystem::MaxForces) &&
         fill(device, colliderBuffer, meets, PhParticleSystem::MaxColliders);
}

void PhVolumeSolver::Impl::leave() {
  const float part = partAt(done);
  leaveAt(lastForces, forces, part);
  leaveAt(lastColliders, colliders, part);
  lastMoment = std::min(double(done) * Step, moment);
}

bool PhVolumeSolver::Impl::ensureTextures(PhGpuDevice &device) {
  if (gain)
    return true;
  for (size_t i = 0; i < 2; ++i) {
    flow.textures[i] = makeGrid(device, kCarried, grid.flow, 1);
    smoke.textures[i] = makeGrid(device, kCarried, grid.smoke);
    pressure.textures[i] = makeGrid(device, kSolved, grid.flow);
    if (!flow.textures[i] || !smoke.textures[i] || !pressure.textures[i])
      return false;
  }
  solid = makeGrid(device, kCarried, grid.flow);
  spin = makeGrid(device, kCarried, grid.flow);
  // The last: with it there are all.
  if (solid && spin)
    gain = makeGrid(device, kSolved, grid.flow);
  isBegun = false;
  isSolidClear = false;
  return gain != nullptr;
}

bool PhVolumeSolver::Impl::ensureBlocks(PhGpuDevice &device) {
  if (blocks.counter)
    return true;
  bool ok = true;
  const auto make = [&](std::unique_ptr<PhGpuBuffer> &buffer, uint32_t bytes,
                        PhGpuBufferType type = PhGpuBufferType::Storage) {
    buffer = device.newBuffer();
    buffer->setType(type);
    buffer->setSize(bytes);
    ok = ok && buffer->create();
  };
  const auto countOf = [](const std::array<uint32_t, 3> &each) {
    return each[0] * each[1] * each[2];
  };
  const uint32_t ofSmoke = countOf(smokeBlocks());
  const uint32_t ofAir = countOf(airBlocks());
  for (auto &filled : blocks.filled)
    make(filled, ofSmoke * 4);
  make(blocks.ahead, ofSmoke * 4);
  make(blocks.reaches, ofSmoke * 8);
  make(blocks.marks, ofSmoke * 4);
  make(blocks.smoke, ofSmoke * 4 + 4);
  make(blocks.contents, ofAir * 4);
  make(blocks.ages, ofAir * 4);
  make(blocks.air, ofAir * 4 + 4);
  // Two times three numbers.
  make(blocks.smokeGroups, 24, PhGpuBufferType::Arguments);
  make(blocks.airGroups, 24, PhGpuBufferType::Arguments);
  std::unique_ptr<PhGpuBuffer> counter;
  make(counter, 4);
  blocks.gaps = makeGrid(device, kCarried, smokeBlocks());
  if (!ok || !blocks.gaps)
    return false;
  // The last: with it there are all.
  blocks.counter = std::move(counter);
  isBegun = false;
  return true;
}

bool PhVolumeSolver::Impl::ensureAhead(PhGpuDevice &device) {
  if (!settings.sharp) {
    flowAhead.reset();
    smokeAhead.reset();
    return true;
  }
  if (flowAhead && smokeAhead)
    return true;
  flowAhead = makeGrid(device, kCarried, grid.flow, 1);
  smokeAhead = makeGrid(device, kCarried, grid.smoke);
  isAheadNew = true;
  return flowAhead && smokeAhead;
}

bool PhVolumeSolver::Impl::ensureShares(PhGpuDevice &device) {
  const auto ensure = [&](std::unique_ptr<PhGpuBuffer> &buffer,
                          const std::array<uint32_t, 3> &cells,
                          uint32_t bytes) {
    if (buffer)
      return true;
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(cells[0] * cells[1] * cells[2] * bytes);
    if (!made->create())
      return false;
    buffer = std::move(made);
    return true;
  };
  return ensure(smokeShares, grid.smoke, 4) &&
         ensure(flowShares, grid.flow, 16);
}

bool PhVolumeSolver::Impl::scatter(PhGpuCommandBuffer &commands,
                                   const Source &source, uint32_t mark) const {
  PipelineCache &cache = pipelineCache();
  PhGpuBuffer *const shares[] = {smokeShares.get(), flowShares.get()};
  ScatterClearUniform clear{};
  // Cells of the smoke are at least 4 each way.
  clear.smokeSize = smokeShares->size() / 16;
  clear.flowSize = flowShares->size() / 16;
  constexpr uint32_t kGroupsAcross = 1024;
  clear.across = kGroupsAcross * kScatterThreads;
  if (!commands.beginComputePass(shares, true))
    return false;
  commands.bindComputePipeline(*cache.stages[ScatterClear]);
  commands.pushComputeUniformData(0, bytesOf(clear));
  commands.dispatch(kGroupsAcross, (std::max(clear.smokeSize, clear.flowSize) +
                                    clear.across - 1) /
                                       clear.across);
  commands.endComputePass();

  const bool isSurface = source.shape == Source::Shape::Surface;
  ScatterUniform u{};
  std::memcpy(u.toBox, source.matrix.data(), sizeof(u.toBox));
  std::copy(grid.flow.begin(), grid.flow.end(), u.flowCells);
  u.ratio = grid.ratio;
  u.cellSize = grid.flowCell;
  u.reach = std::max(source.reach, 0.0f);
  u.softness = std::max(source.softness, 0.0f);
  u.along = source.along;
  u.stride = 1;
  u.mark = mark;
  if (isSurface) {
    u.triangles = source.count;
    u.layout = source.vertexLayout == PhMeshVertexLayout::Packed;
    // As the shader has it.
    const float fine = grid.flowCell / float(grid.ratio);
    const float reach = std::clamp(u.reach, fine, 3.0f * fine);
    const float disc = std::numbers::pi_v<float> * reach * reach;
    u.count = uint32_t(
        std::clamp(kBallsDeep * source.area / disc, 64.0f, float(MostBalls)));
  } else {
    u.stride = (source.count + MostBalls - 1) / MostBalls;
    u.count = (source.count + u.stride - 1) / u.stride;
    u.layout = source.layout == PhPointLayout::Full;
  }
  PhGpuBuffer *const written[] = {shares[0], shares[1], blocks.marks.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline(
      *cache.stages[isSurface ? ScatterSurface : ScatterPoints]);
  if (isSurface) {
    PhGpuBuffer *const read[] = {source.vertices, source.triangles};
    commands.bindComputeStorageBuffers(0, read);
  } else {
    PhGpuBuffer *const read[] = {source.points};
    commands.bindComputeStorageBuffers(0, read);
  }
  commands.pushComputeUniformData(0, bytesOf(u));
  commands.dispatch((u.count + kScatterThreads - 1) / kScatterThreads);
  commands.endComputePass();
  return true;
}

VolumeUniform PhVolumeSolver::Impl::uniform(size_t sourceCount) const {
  const auto kept = [](float lost) {
    return float(std::exp(-Step * std::max(lost, 0.0f)));
  };
  VolumeUniform u{};
  std::copy(grid.flow.begin(), grid.flow.end(), u.flowCells);
  u.ratio = grid.ratio;
  u.cellSize = grid.flowCell;
  u.timeStep = float(Step);
  u.isClosed = settings.closed;
  u.sourceCount = uint32_t(sourceCount);
  const Eigen::Vector3f up = settings.up.toEigen();
  if (up.norm() > 1e-6f)
    put(u.up, PhVector3f(Eigen::Vector3f(up.normalized())));
  u.lift = settings.lift;
  u.weight = settings.weight;
  u.flowKept = kept(settings.drag);
  u.heatKept = kept(settings.cooling);
  u.smokeKept = kept(settings.fading);
  u.forceCount = forceCount;
  u.colliderCount = colliderCount;
  const double passed = moment - lastMoment;
  u.pace = passed > 1e-9 ? float(1.0 / passed) : 0.0f;
  u.swirl = std::max(settings.swirl, 0.0f);
  u.turbulence = settings.turbulence;
  u.turbulenceSize = std::max(settings.turbulenceSize, 1e-3f);
  u.turbulenceSpeed = settings.turbulenceSpeed;
  u.isSharp = settings.sharp;
  u.isSparse = settings.onlyNearSmoke;
  return u;
}

PhVector3f PhVolumeSolver::Grid::size() const {
  return PhVector3f(float(flow[0]) * flowCell, float(flow[1]) * flowCell,
                    float(flow[2]) * flowCell);
}

PhVolumeSolver::Grid PhVolumeSolver::gridOf(const Settings &settings) {
  Grid grid;
  grid.ratio = std::clamp(settings.flowRatio, 1u, 4u);
  const std::array<float, 3> size = {std::max(settings.size.x(), 1e-3f),
                                     std::max(settings.size.y(), 1e-3f),
                                     std::max(settings.size.z(), 1e-3f)};
  const float longest = std::max({size[0], size[1], size[2]});
  const uint32_t most =
      (settings.onlyNearSmoke ? MaxCellsNearSmoke : MaxCells) / grid.ratio;
  // What is a hair over a whole number of cells is that number.
  constexpr float kHair = 1e-3f;
  grid.flowCell = std::max(settings.cellSize * float(grid.ratio),
                           longest / (float(most) + 0.5f * kHair));
  // In a cube of MaxCells it comes to the same.
  grid.flowCell = std::max(grid.flowCell,
                           std::cbrt(size[0] * size[1] * size[2]) /
                               (float(MaxCells / grid.ratio) + 0.5f * kHair));
  for (size_t i = 0; i < 3; ++i) {
    grid.flow[i] =
        std::clamp(uint32_t(std::ceil(size[i] / grid.flowCell - kHair)),
                   kLeastCells, most);
    grid.smoke[i] = grid.flow[i] * grid.ratio;
  }
  return grid;
}

PhVolumeSolver::PhVolumeSolver() : _impl(std::make_unique<Impl>()) {}

PhVolumeSolver::~PhVolumeSolver() = default;

bool PhVolumeSolver::isSupported(const PhGpuDevice &device) {
  return std::ranges::all_of(
      std::array{kCarried, kSolved}, [&](PhGpuTextureFormat format) {
        return device.supportsTextureFormat(format, PhGpuTextureType::Texture3D,
                                            usage());
      });
}

void PhVolumeSolver::setSettings(const Settings &settings) {
  _impl->settings = settings;
  const Grid grid = gridOf(settings);
  if (grid == _impl->grid)
    return;
  release();
  _impl->grid = grid;
}

const PhVolumeSolver::Settings &PhVolumeSolver::settings() const {
  return _impl->settings;
}

const PhVolumeSolver::Grid &PhVolumeSolver::grid() const { return _impl->grid; }

void PhVolumeSolver::moveTo(double seconds) {
  // A frame's time is a rounding short of the step it falls on.
  const auto goal = uint64_t(std::floor(std::max(seconds, 0.0) / Step + 1e-4));
  if (goal < _impl->done)
    clear();
  _impl->goal = goal;
  _impl->moment = std::max(seconds, 0.0);
}

void PhVolumeSolver::clear() {
  _impl->done = 0;
  _impl->goal = 0;
  _impl->isBegun = false;
  _impl->lastForces.clear();
  _impl->lastColliders.clear();
  _impl->lastMoment = 0.0;
}

void PhVolumeSolver::setForces(std::vector<PhParticleSystem::Force> forces) {
  // Air is not blown about by air.
  std::erase_if(forces, [](const auto &force) {
    return force.force.kind == PhParticleForceKind::Field;
  });
  forces.resize(std::min(forces.size(), PhParticleSystem::MaxForces));
  _impl->forces = std::move(forces);
}

void PhVolumeSolver::setColliders(
    std::vector<PhParticleSystem::Collider> colliders) {
  // One squashed flat is nowhere.
  std::erase_if(colliders, [](const auto &collider) {
    return !collider.matrix.toEigen().inverse().allFinite();
  });
  colliders.resize(std::min(colliders.size(), PhParticleSystem::MaxColliders));
  _impl->colliders = std::move(colliders);
}

uint64_t PhVolumeSolver::behind() const { return _impl->goal - _impl->done; }

void PhVolumeSolver::skipBehind() { _impl->done = _impl->goal; }

bool PhVolumeSolver::prepare(std::span<const Source> sources,
                             uint32_t mostSteps, PhGpuCommandBuffer *given) {
  const uint64_t steps = std::min<uint64_t>(behind(), mostSteps);
  if (steps == 0 && _impl->isBegun)
    return true;
  PhGpuDevice *device = gpuDevice();
  PipelineCache &cache = pipelineCache();
  if (!device || !isSupported(*device) || !ensure(cache) ||
      !_impl->ensureTextures(*device) || !_impl->ensureAhead(*device) ||
      !_impl->ensureBlocks(*device) || !_impl->upload(*device, sources))
    return false;

  SourcesUniform blowing{};
  size_t shapes = 0;
  std::vector<const Source *> scattered;
  for (const Source &source :
       sources.first(std::min(sources.size(), MaxSources))) {
    if (source.isScattered()) {
      const bool isThere = source.shape == Source::Shape::Points
                               ? source.points != nullptr
                               : source.vertices && source.triangles;
      if (isThere && source.count > 0 && source.matrix.toEigen().allFinite())
        scattered.push_back(&source);
      continue;
    }
    const bool isField = source.shape == Source::Shape::Field;
    if (isField && !source.field)
      continue;
    SourceUniform &u = blowing[shapes++];
    const Eigen::Matrix4f toSource = source.matrix.toEigen().inverse();
    // One scaled to nothing lets nothing in.
    if (!toSource.allFinite())
      continue;
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 4; ++column)
        u.rows[row][column] = toSource(row, column);
    put(u.halfSize, PhVector3f(std::max(source.halfSize.x(), 1e-4f),
                               std::max(source.halfSize.y(), 1e-4f),
                               std::max(source.halfSize.z(), 1e-4f)));
    u.shape = float(source.shape);
    u.field = isField ? _impl->fields.at(source.field.get()) : 0.0f;
    u.along = isField ? source.along : 0.0f;
    put(u.color, PhVector3f(source.color.r, source.color.g, source.color.b));
    u.softness = std::max(source.softness, 0.0f);
    put(u.velocity, source.velocity);
    u.grip = std::max(source.grip, 0.0f);
    u.smoke = source.density;
    u.heat = source.heat;
  }
  VolumeUniform volume = _impl->uniform(shapes);
  if (!scattered.empty() && !_impl->ensureShares(*device))
    return false;

  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  if (!commands)
    return false;

  // A pass each: a stage goes on from the last one's result. In place, as
  // what still reads them was sent before.
  struct Work {
    std::initializer_list<PhGpuTexture *> written;
    std::initializer_list<PhGpuTexture *> read;
    std::vector<PhGpuBuffer *> readBuffers = {};
    std::vector<PhGpuBuffer *> writtenBuffers = {};
    // After the cells' own.
    std::vector<PhByteArray> more = {};
    // For all of these, by as many as the stage has in a group; or, without
    // them, as many groups as the GPU finds there.
    std::array<uint32_t, 3> cells{};
    PhGpuBuffer *groups = nullptr;
    uint32_t groupsAt = 0;
  };
  const auto run = [&](Stage stage, const Work &work) {
    std::vector<PhGpuStorageTextureTarget> targets;
    for (PhGpuTexture *texture : work.written)
      targets.push_back({texture});
    if (!commands->beginComputePass(targets, work.writtenBuffers, true))
      return false;
    commands->bindComputePipeline(*cache.stages[stage]);
    const bool isBetween = stage == Flow || stage == Smoke ||
                           stage == FlowAhead || stage == SmokeAhead ||
                           stage == SmokeIn;
    uint32_t slot = 0;
    for (PhGpuTexture *texture : work.read)
      commands->bindComputeSampler(slot++, *texture,
                                   isBetween ? *cache.between : *cache.exact);
    if (!work.readBuffers.empty())
      commands->bindComputeStorageBuffers(0, work.readBuffers);
    uint32_t uniform = 0;
    // That one knows of no cells.
    if (stage != BlocksFinish)
      commands->pushComputeUniformData(uniform++, bytesOf(volume));
    for (const PhByteArray &more : work.more)
      commands->pushComputeUniformData(uniform++, more);
    if (work.groups) {
      commands->dispatchIndirect(*work.groups, work.groupsAt);
    } else {
      const auto groups = [threads = threadsOf(stage)](uint32_t count) {
        return (count + threads - 1) / threads;
      };
      commands->dispatch(groups(work.cells[0]), groups(work.cells[1]),
                         groups(work.cells[2]));
    }
    commands->endComputePass();
    return true;
  };

  const auto runAll = [&] {
    Turns &flow = _impl->flow, &smoke = _impl->smoke,
          &pressure = _impl->pressure;
    PhGpuTexture &gain = *_impl->gain, &solid = *_impl->solid,
                 &spin = *_impl->spin;
    PhGpuBuffer *const forces = _impl->forceBuffer.get(), *const fields =
                                                              _impl->fields
                                                                  .buffer();
    const PhByteArray shaped = bytesOf(blowing);
    // Bound whether or not they are looked at.
    PhGpuTexture *const flowAhead = _impl->flowAhead.get(),
                        *const smokeAhead = _impl->smokeAhead.get();
    const Impl::Blocks &blocks = _impl->blocks;
    const auto smokeBlocks = _impl->smokeBlocks();
    const auto airBlocks = _impl->airBlocks();
    const uint32_t ratio = _impl->grid.ratio;
    const auto filled = [&](bool next) {
      return blocks.filled[next ? 1 - smoke.current : smoke.current].get();
    };

    // Over the blocks on a list. The air's has two sizes of group: of 4 cells,
    // and of a whole block for the pressure.
    const auto overAir = [&](Stage stage, Work work) {
      work.readBuffers.push_back(blocks.air.get());
      if (volume.isSparse)
        work.groups = blocks.airGroups.get();
      else
        work.cells = {flow.now().width(), flow.now().height(),
                      flow.now().depthOrLayers()};
      work.groupsAt = stage == Pressure ? 12 : 0;
      return run(stage, work);
    };
    const auto overSmoke = [&](Stage stage, Work work) {
      work.readBuffers.push_back(blocks.smoke.get());
      work.groups = blocks.smokeGroups.get();
      return run(stage, work);
    };
    const auto finish = [&](PhGpuBuffer *list, PhGpuBuffer *groups,
                            std::array<uint32_t, 4> each) {
      return run(BlocksFinish,
                 {.written = {},
                  .read = {},
                  .writtenBuffers = {blocks.counter.get(), list, groups},
                  .more = {bytesOf(each)},
                  .cells = {1, 1, 1}});
    };
    const auto wantSmoke = [&](PhGpuBuffer *from, PhGpuBuffer *to,
                               WantedUniform::Way way, uint32_t marks,
                               bool hasShapes) {
      return run(BlocksSmoke,
                 {.written = {},
                  .read = {},
                  .readBuffers = {from, blocks.reaches.get(),
                                  blocks.marks.get(), fields},
                  .writtenBuffers = {to, blocks.smoke.get(),
                                     blocks.counter.get()},
                  .more = {shaped,
                           bytesOf(WantedUniform{way, marks, hasShapes})},
                  .cells = smokeBlocks}) &&
             finish(blocks.smoke.get(), blocks.smokeGroups.get(),
                    {ratio * ratio * ratio});
    };
    const auto wantAir = [&] {
      return (!volume.isSparse ||
              run(BlocksContents,
                  {.written = {},
                   .read = {},
                   .readBuffers = {filled(false), blocks.reaches.get(),
                                   blocks.marks.get(), fields},
                   .writtenBuffers = {blocks.contents.get()},
                   .more = {shaped, bytesOf(WantedUniform{
                                        WantedUniform::AsItIs,
                                        scattered.empty() ? 0u : ~0u, 1})},
                   .cells = airBlocks})) &&
             run(BlocksAir,
                 {.written = {},
                  .read = {},
                  .readBuffers = {blocks.contents.get()},
                  .writtenBuffers = {blocks.ages.get(), blocks.air.get(),
                                     blocks.counter.get()},
                  .cells = airBlocks}) &&
             finish(blocks.air.get(), blocks.airGroups.get(), {8, 1});
    };

    // Which of them the shares are of: where they are is the same for all the
    // steps, so one alone is scattered once.
    const Source *held = nullptr;
    const auto hold = [&](size_t i) {
      if (scattered[i] == held)
        return true;
      held = scattered[i];
      return _impl->scatter(*commands, *held, 1u << i);
    };
    const auto lettingOf = [&](const Source &source) {
      LettingUniform letting{};
      put(letting.color,
          PhVector3f(source.color.r, source.color.g, source.color.b));
      letting.smoke = source.density;
      put(letting.velocity, source.velocity);
      letting.grip = std::max(source.grip, 0.0f);
      letting.heat = source.heat;
      return bytesOf(letting);
    };

    const auto clear = [&](PhGpuTexture &flow, PhGpuTexture &smoke,
                           PhGpuTexture &pressure) {
      return run(Clear, {.written = {&flow, &smoke, &pressure},
                         .read = {},
                         .cells = {std::max(smoke.width(), flow.width()),
                                   std::max(smoke.height(), flow.height()),
                                   std::max(smoke.depthOrLayers(),
                                            flow.depthOrLayers())}});
    };
    if (!_impl->isBegun &&
        (!clear(flow.now(), smoke.now(), pressure.now()) ||
         !clear(flow.next(), smoke.next(), pressure.next()) ||
         !run(
             BlocksWipe,
             {.written = {},
              .read = {},
              .writtenBuffers = {blocks.filled[0].get(), blocks.filled[1].get(),
                                 blocks.ahead.get(), blocks.reaches.get(),
                                 blocks.ages.get(), blocks.counter.get()},
              .cells = {std::max(smokeBlocks[0], airBlocks[0]),
                        std::max(smokeBlocks[1], airBlocks[1]),
                        std::max(smokeBlocks[2], airBlocks[2])}})))
      return false;
    // The pressure's next is written before it is read.
    if (_impl->isAheadNew && !clear(*flowAhead, *smokeAhead, pressure.next()))
      return false;
    _impl->isAheadNew = false;
    if (!scattered.empty() &&
        !run(BlocksWipeMarks, {.written = {},
                               .read = {},
                               .writtenBuffers = {blocks.marks.get()},
                               .cells = smokeBlocks}))
      return false;
    // The air is worked out round them, so where they are is asked for first.
    if (volume.isSparse)
      for (size_t i = 0; i < scattered.size(); ++i)
        if (!hold(i))
          return false;

    for (uint64_t step = 0; step < steps; ++step) {
      volume.part = _impl->partAt(_impl->done + step + 1);
      volume.now = float(double(_impl->done + step) * Step);
      if ((!_impl->colliders.empty() || !_impl->isSolidClear) &&
          !run(Solid, {.written = {&solid},
                       .read = {},
                       .readBuffers = {_impl->colliderBuffer.get(), fields},
                       .cells = _impl->grid.flow}))
        return false;
      _impl->isSolidClear = _impl->colliders.empty();
      if (!wantAir())
        return false;
      if (volume.swirl > 0.0f &&
          !overAir(Spin, {.written = {&spin}, .read = {&flow.now()}}))
        return false;
      if (flowAhead &&
          !overAir(FlowAhead, {.written = {flowAhead}, .read = {&flow.now()}}))
        return false;
      if (!overAir(Flow, {.written = {&flow.next()},
                          .read = {&flow.now(), &smoke.now(), &solid, &spin,
                                   flowAhead ? flowAhead : &flow.now()},
                          .readBuffers = {forces, fields},
                          .more = {shaped}}))
        return false;
      flow.turn();
      for (size_t i = 0; i < scattered.size(); ++i) {
        if (!hold(i) ||
            !overAir(FlowIn, {.written = {&flow.next()},
                              .read = {&flow.now(), &solid},
                              .readBuffers = {_impl->flowShares.get()},
                              .more = {lettingOf(*scattered[i])}}))
          return false;
        flow.turn();
      }
      if (!overAir(Gain, {.written = {&gain}, .read = {&flow.now(), &solid}}))
        return false;
      // From the last step's, which is near it already.
      for (uint32_t left = _impl->settings.pressureRounds; left > 0;) {
        const std::array<uint32_t, 4> rounds{std::min(left, 2u)};
        left -= rounds[0];
        if (!overAir(Pressure, {.written = {&pressure.next()},
                                .read = {&pressure.now(), &gain, &solid},
                                .more = {bytesOf(rounds)}}))
          return false;
        pressure.turn();
      }
      if (!overAir(Project, {.written = {&flow.next()},
                             .read = {&flow.now(), &pressure.now(), &solid}}))
        return false;
      flow.turn();

      if (!run(BlocksReach, {.written = {},
                             .read = {&flow.now()},
                             .writtenBuffers = {blocks.reaches.get()},
                             .cells = smokeBlocks}))
        return false;
      if (smokeAhead &&
          (!wantSmoke(filled(false), blocks.ahead.get(), WantedUniform::Carried,
                      0, false) ||
           !overSmoke(SmokeAhead, {.written = {smokeAhead},
                                   .read = {&flow.now(), &smoke.now()},
                                   .writtenBuffers = {blocks.ahead.get()}})))
        return false;
      if (!wantSmoke(
              smokeAhead ? blocks.ahead.get() : filled(false), filled(true),
              smokeAhead ? WantedUniform::Beside : WantedUniform::Carried, 0,
              true) ||
          !overSmoke(Smoke, {.written = {&smoke.next()},
                             .read = {&flow.now(), &smoke.now(), &solid,
                                      smokeAhead ? smokeAhead : &smoke.now()},
                             .readBuffers = {forces, fields},
                             .writtenBuffers = {filled(true)},
                             .more = {shaped}}))
        return false;
      smoke.turn();
      for (size_t i = 0; i < scattered.size(); ++i) {
        if (!hold(i) ||
            !wantSmoke(filled(false), filled(true), WantedUniform::AsItIs,
                       1u << i, false) ||
            !overSmoke(SmokeIn, {.written = {&smoke.next()},
                                 .read = {&smoke.now(), &solid},
                                 .readBuffers = {_impl->smokeShares.get()},
                                 .writtenBuffers = {filled(true)},
                                 .more = {lettingOf(*scattered[i])}}))
          return false;
        smoke.turn();
      }
    }
    return run(Gaps, {.written = {blocks.gaps.get()},
                      .read = {},
                      .readBuffers = {filled(false), blocks.reaches.get()},
                      .cells = smokeBlocks}) &&
           (!own || own->submit(false));
  };
  if (!runAll()) {
    // Some of it may have run: from the beginning, then.
    _impl->isBegun = false;
    _impl->isSolidClear = false;
    _impl->done = 0;
    return false;
  }
  _impl->isBegun = true;
  _impl->done += steps;
  if (steps > 0)
    _impl->leave();
  return true;
}

PhGpuTexture *PhVolumeSolver::smoke() const {
  return _impl->isBegun ? &_impl->smoke.now() : nullptr;
}

PhGpuTexture *PhVolumeSolver::flow() const {
  return _impl->isBegun ? &_impl->flow.now() : nullptr;
}

PhGpuTexture *PhVolumeSolver::gaps() const {
  return _impl->isBegun ? _impl->blocks.gaps.get() : nullptr;
}

uint32_t PhVolumeSolver::gapBlock() const {
  return kSmokeBlock * _impl->grid.ratio;
}

std::vector<PhVolumeSolver::Cell> PhVolumeSolver::readSmoke() const {
  return readCells(smoke());
}

std::vector<PhVolumeSolver::Cell> PhVolumeSolver::readFlow() const {
  return readCells(flow());
}

void PhVolumeSolver::release() {
  clear();
  _impl->flow = {};
  _impl->smoke = {};
  _impl->pressure = {};
  _impl->gain.reset();
  _impl->solid.reset();
  _impl->spin.reset();
  _impl->flowAhead.reset();
  _impl->smokeAhead.reset();
  _impl->smokeShares.reset();
  _impl->flowShares.reset();
  _impl->blocks = {};
}
