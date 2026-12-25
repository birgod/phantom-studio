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
#include <utility>

#include <Eigen/Geometry>

namespace {

constexpr auto kCarried = PhGpuTextureFormat::RGBA16F;
// Halves would leave a hundredth of the flow unsolved.
constexpr auto kSolved = PhGpuTextureFormat::R32F;
constexpr uint32_t kThreads = 4;
constexpr uint32_t kLeastCells = 4;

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
  float unused[3];
};
static_assert(sizeof(VolumeUniform) == 112);

struct SourceUniform {
  float rows[3][4];
  float halfSize[3];
  float isBox;
  float color[3];
  float softness;
  float velocity[3];
  float grip;
  float smoke;
  float heat;
  float unused[2];
};
static_assert(sizeof(SourceUniform) == 112);
using SourcesUniform = std::array<SourceUniform, PhVolumeSolver::MaxSources>;
// What SDL lets a shader see of one block.
static_assert(sizeof(SourcesUniform) <= 4096);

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
  StageCount
};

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
  };
  constexpr std::array<Made, StageCount> kMade = {{
      {"exe://shader/volume_clear.comp.spv", 0, 0, 3, 1},
      {"exe://shader/volume_solid.comp.spv", 0, 1, 1, 1},
      {"exe://shader/volume_spin.comp.spv", 1, 0, 1, 1},
      {"exe://shader/volume_flow.comp.spv", 4, 1, 1, 2},
      {"exe://shader/volume_gain.comp.spv", 2, 0, 1, 1},
      {"exe://shader/volume_pressure.comp.spv", 3, 0, 1, 1},
      {"exe://shader/volume_project.comp.spv", 3, 0, 1, 1},
      {"exe://shader/volume_smoke.comp.spv", 3, 1, 1, 2},
  }};
  for (size_t i = 0; i < StageCount; ++i) {
    PhGpuComputePipeline::Desc desc;
    desc.path = kMade[i].path;
    desc.samplers = kMade[i].samplers;
    desc.readOnlyStorageBuffers = kMade[i].buffers;
    desc.readWriteStorageTextures = kMade[i].textures;
    desc.uniformBuffers = kMade[i].uniforms;
    desc.threadsX = desc.threadsY = desc.threadsZ = kThreads;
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

  using Force = PhParticleSystem::Force;
  using Collider = PhParticleSystem::Collider;
  std::vector<Force> forces, lastForces;
  std::vector<Collider> colliders, lastColliders;
  // In seconds: when these are where they are, and when the last ones were.
  double moment = 0.0;
  double lastMoment = 0.0;
  std::unique_ptr<PhGpuBuffer> forceBuffer, colliderBuffer;
  uint32_t forceCount = 0;
  // `solid` says there is nothing.
  bool isSolidClear = false;

  bool ensureTextures(PhGpuDevice &device);
  bool upload(PhGpuDevice &device);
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

bool PhVolumeSolver::Impl::upload(PhGpuDevice &device) {
  std::vector<PhForceEntry> pulls;
  for (const Force &force : forces)
    if (const auto entry = phEntryOf(force, phPlaceBefore(lastForces, force)))
      pulls.push_back(*entry);
  std::vector<PhColliderEntry> meets;
  for (const Collider &collider : colliders)
    meets.push_back(
        phEntryOf(collider, phPlaceBefore(lastColliders, collider)));
  forceCount = uint32_t(pulls.size());
  return fill(device, forceBuffer, pulls, PhParticleSystem::MaxForces) &&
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
  u.colliderCount = uint32_t(colliders.size());
  const double passed = moment - lastMoment;
  u.pace = passed > 1e-9 ? float(1.0 / passed) : 0.0f;
  u.swirl = std::max(settings.swirl, 0.0f);
  u.turbulence = settings.turbulence;
  u.turbulenceSize = std::max(settings.turbulenceSize, 1e-3f);
  u.turbulenceSpeed = settings.turbulenceSpeed;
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
  const uint32_t most = MaxCells / grid.ratio;
  // What is a hair over a whole number of cells is that number.
  constexpr float kHair = 1e-3f;
  grid.flowCell = std::max(settings.cellSize * float(grid.ratio),
                           longest / (float(most) + 0.5f * kHair));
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
      !_impl->ensureTextures(*device) || !_impl->upload(*device))
    return false;

  sources = sources.first(std::min(sources.size(), MaxSources));
  VolumeUniform volume = _impl->uniform(sources.size());
  SourcesUniform blowing{};
  for (size_t i = 0; i < sources.size(); ++i) {
    const Source &source = sources[i];
    SourceUniform &u = blowing[i];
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
    u.isBox = source.shape == Source::Shape::Box ? 1.0f : 0.0f;
    put(u.color, PhVector3f(source.color.r, source.color.g, source.color.b));
    u.softness = std::max(source.softness, 0.0f);
    put(u.velocity, source.velocity);
    u.grip = std::max(source.grip, 0.0f);
    u.smoke = source.density;
    u.heat = source.heat;
  }

  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  if (!commands)
    return false;

  // A pass each: a stage goes on from the last one's result. In place, as
  // what still reads them was sent before.
  const auto run = [&](Stage stage,
                       std::initializer_list<PhGpuTexture *> written,
                       std::initializer_list<PhGpuTexture *> read,
                       PhGpuBuffer *buffer = nullptr) {
    std::vector<PhGpuStorageTextureTarget> targets;
    for (PhGpuTexture *texture : written)
      targets.push_back({texture});
    if (!commands->beginComputePass(targets, {}, true))
      return false;
    commands->bindComputePipeline(*cache.stages[stage]);
    const bool isBetween = stage == Flow || stage == Smoke;
    uint32_t slot = 0;
    for (PhGpuTexture *texture : read)
      commands->bindComputeSampler(slot++, *texture,
                                   isBetween ? *cache.between : *cache.exact);
    if (buffer)
      commands->bindComputeStorageBuffers(0, {&buffer, 1});
    commands->pushComputeUniformData(0, bytesOf(volume));
    if (isBetween)
      commands->pushComputeUniformData(1, bytesOf(blowing));
    std::array<uint32_t, 3> cells{};
    for (const PhGpuTexture *texture : written) {
      cells[0] = std::max(cells[0], texture->width());
      cells[1] = std::max(cells[1], texture->height());
      cells[2] = std::max(cells[2], texture->depthOrLayers());
    }
    const auto groups = [](uint32_t count) {
      return (count + kThreads - 1) / kThreads;
    };
    commands->dispatch(groups(cells[0]), groups(cells[1]), groups(cells[2]));
    commands->endComputePass();
    return true;
  };

  const auto runAll = [&] {
    Turns &flow = _impl->flow, &smoke = _impl->smoke,
          &pressure = _impl->pressure;
    PhGpuTexture &gain = *_impl->gain, &solid = *_impl->solid,
                 &spin = *_impl->spin;
    PhGpuBuffer *const forces = _impl->forceBuffer.get();
    if (!_impl->isBegun &&
        !run(Clear, {&flow.now(), &smoke.now(), &pressure.now()}, {}))
      return false;
    for (uint64_t step = 0; step < steps; ++step) {
      volume.part = _impl->partAt(_impl->done + step + 1);
      volume.now = float(double(_impl->done + step) * Step);
      if ((!_impl->colliders.empty() || !_impl->isSolidClear) &&
          !run(Solid, {&solid}, {}, _impl->colliderBuffer.get()))
        return false;
      _impl->isSolidClear = _impl->colliders.empty();
      if (volume.swirl > 0.0f && !run(Spin, {&spin}, {&flow.now()}))
        return false;
      if (!run(Flow, {&flow.next()}, {&flow.now(), &smoke.now(), &solid, &spin},
               forces))
        return false;
      flow.turn();
      if (!run(Gain, {&gain}, {&flow.now(), &solid}))
        return false;
      // From the last step's, which is near it already.
      for (uint32_t i = 0; i < _impl->settings.pressureRounds; ++i) {
        if (!run(Pressure, {&pressure.next()},
                 {&pressure.now(), &gain, &solid}))
          return false;
        pressure.turn();
      }
      if (!run(Project, {&flow.next()}, {&flow.now(), &pressure.now(), &solid}))
        return false;
      flow.turn();
      if (!run(Smoke, {&smoke.next()}, {&flow.now(), &smoke.now(), &solid},
               forces))
        return false;
      smoke.turn();
    }
    return !own || own->submit(false);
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
}
