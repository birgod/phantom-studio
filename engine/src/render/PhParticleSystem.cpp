#include "render/PhParticleSystem.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGpuSort.hpp"
#include "render/PhSceneDepth.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

namespace {

constexpr uint32_t kTableEntries = 64;
constexpr uint32_t kTableFloats = 8;
constexpr uint32_t kThreads = 64;
// What one frame may take on: catching up after a seek must not hold the
// picture for seconds.
constexpr uint64_t kParticlesPerFrame = 8'000'000;
constexpr size_t kLeastSteps = 4;
constexpr size_t kMostSteps = 240;
// Two ways of adding frames up to the same moment differ by this much.
constexpr double kSameMoment = 1e-6;

struct StepUniform {
  float emitterFrom[16];
  float emitterTo[16];
  uint32_t range[4];
  uint32_t born[4];
  float timing[4];
  float shape[4];
  float launch[4];
  float body[4];
  float fall[4];
  float air[4];
  float swirl[4];
  float colorA[4];
  float colorB[4];
  float sourceFrom[16];
  float sourceTo[16];
  uint32_t source[4];
  uint32_t sourcePicture[4];
};
static_assert(sizeof(StepUniform) == 464);

struct DrawUniform {
  float viewProjection[16];
  float model[16];
  float right[4];
  float up[4];
  float eye[4];
  uint32_t range[4];
  float looks[4];
  float turning[4];
  float tint[4];
  float sheet[4];
  float away[4];
};
static_assert(sizeof(DrawUniform) == 272);

struct KeysUniform {
  float model[16];
  float eye[4];
  uint32_t range[4];
  float timing[4];
  bool operator==(const KeysUniform &) const = default;
};
static_assert(sizeof(KeysUniform) == 112);

float radians(float degrees) {
  return degrees * std::numbers::pi_v<float> / 180.0f;
}

void put(float (&to)[4], const PhVector3f &v, float w) {
  to[0] = v.x();
  to[1] = v.y();
  to[2] = v.z();
  to[3] = w;
}

void put(float (&to)[4], const PhVector2f &a, const PhVector2f &b) {
  to[0] = a.x();
  to[1] = a.y();
  to[2] = b.x();
  to[3] = b.y();
}

void put(float (&to)[4], const PhColor &c) {
  to[0] = c.r;
  to[1] = c.g;
  to[2] = c.b;
  to[3] = c.a;
}

// Where a view looks from: its place, or without perspective the way it looks.
struct Sight {
  Eigen::Vector3f forward;
  bool flat = false;

  explicit Sight(const PhMatrix4f &viewProjection) {
    const Eigen::Matrix4f vp = viewProjection.toEigen();
    const Eigen::Matrix4f inverse = vp.inverse();
    const auto unproject = [&](float z) {
      const Eigen::Vector4f p = inverse * Eigen::Vector4f(0.0f, 0.0f, z, 1.0f);
      return Eigen::Vector3f(p.head<3>() / p.w());
    };
    forward = (unproject(1.0f) - unproject(0.0f)).normalized();
    flat = vp.row(3).head<3>().norm() < 1e-6f;
  }
  void write(float (&to)[4], const PhVector3f &cameraPosition) const {
    put(to, flat ? PhVector3f(forward) : cameraPosition, flat ? 1.0f : 0.0f);
  }
};

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

struct DrawKey {
  PhGpuTextureFormat colorFormat;
  bool hasDepth;
  PhGpuSampleCount samples;
  bool additive;
  bool textured;
  bool soft;
  auto operator<=>(const DrawKey &) const = default;
};

// The pipelines, for the whole process: a scene may hold any number of
// emitters. Dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, 4> steps; // [source]
  std::unique_ptr<PhGpuComputePipeline> keys;
  // [textured][soft]
  std::array<std::array<std::unique_ptr<PhGpuShader>, 2>, 2> shaders;
  std::map<DrawKey, std::unique_ptr<PhGpuPipeline>> draws;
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

// Under the cache's lock.
void dropAtTeardown(PipelineCache &cache) {
  auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
  if (cache.teardownServer == &server)
    return;
  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &dropped = pipelineCache();
    std::lock_guard lock(dropped.mutex);
    for (auto &step : dropped.steps)
      step.reset();
    dropped.keys.reset();
    dropped.draws.clear();
    dropped.shaders = {};
    dropped.teardownServer = nullptr;
  });
}

PhGpuComputePipeline *stepPipeline(PhGpuDevice &device,
                                   PhParticleSystem::Source::Kind kind) {
  using Kind = PhParticleSystem::Source::Kind;
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.steps[static_cast<size_t>(kind)];
  if (slot)
    return slot.get();
  dropAtTeardown(cache);
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.readOnlyStorageBuffers = 1; // the table over life
  switch (kind) {
  case Kind::None:
    desc.path = "exe://shader/particles.comp.spv";
    break;
  case Kind::Mesh:
    desc.path = "exe://shader/particles_mesh.comp.spv";
    desc.readOnlyStorageBuffers = 3;
    break;
  case Kind::Points:
    desc.path = "exe://shader/particles_points.comp.spv";
    desc.readOnlyStorageBuffers = 2;
    break;
  case Kind::Texture:
    desc.path = "exe://shader/particles_texture.comp.spv";
    desc.samplers = 1;
    break;
  }
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

PhGpuComputePipeline *keysPipeline(PhGpuDevice &device) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (cache.keys)
    return cache.keys.get();
  dropAtTeardown(cache);
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/particle_keys.comp.spv";
  desc.readOnlyStorageBuffers = 2;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  cache.keys = std::move(made);
  return cache.keys.get();
}

PhGpuPipeline *drawPipeline(PhGpuDevice &device, const DrawKey &key) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.draws[key];
  if (slot)
    return slot.get();
  dropAtTeardown(cache);
  auto &shader = cache.shaders[key.textured][key.soft];
  if (!shader) {
    auto made = device.newShader();
    if (!made->loadVertexBytecodeFromFile("exe://shader/particle.vert.spv") ||
        !made->loadFragmentBytecodeFromFile(
            std::string("exe://shader/particle") +
            (key.textured ? "_textured" : "") + (key.soft ? "_soft" : "") +
            ".frag.spv"))
      return nullptr;
    made->setVertexUniformBufferCount(1);
    made->setVertexStorageBufferCount(3);
    made->setFragmentUniformBufferCount(1);
    made->setFragmentSamplerCount((key.textured ? 1 : 0) + (key.soft ? 1 : 0));
    if (!made->create() || !made->isValid())
      return nullptr;
    shader = std::move(made);
  }
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats.push_back(key.colorFormat);
  desc.sampleCount = key.samples;
  desc.depthTestEnable = key.hasDepth;
  desc.depthWriteEnable = false;
  if (key.hasDepth)
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::One;
  desc.dstColorBlendFactor =
      key.additive ? PhGpuBlendFactor::One : PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  slot = std::move(pipeline);
  return slot.get();
}

// How many have come after `steps`, all from one rate since `from`. Computed
// from there rather than summed, so that every way to a step agrees on it.
struct Emission {
  double base = 0.0;
  uint64_t from = 0;
  double rate = 0.0;

  double at(uint64_t step) const {
    return base +
           rate * static_cast<double>(step - from) * PhParticleSystem::Step;
  }
  void setRate(uint64_t step, double newRate) {
    if (newRate == rate)
      return;
    base = at(step);
    from = step;
    rate = newRate;
  }
};

} // namespace

struct PhParticleSystem::Impl {
  std::shared_ptr<const PhParticleSettings> settings =
      std::make_shared<const PhParticleSettings>();
  uint32_t capacity = 0;

  // ── The CPU's side of it: which numbers there are ─────────────────────────
  bool begun = false;
  uint64_t planned = 0; // steps decided so far
  Emission emission;
  uint64_t nextNumber = 0;
  // Those born in one step that something can still be left of.
  struct Births {
    uint64_t first = 0;
    uint64_t expires = 0; // the step by which all of them have died
  };
  std::deque<Births> births;
  bool overflowing = false;

  double lastTime = 0.0;
  PhMatrix4f lastMatrix = PhMatrix4f::Identity();
  PhMatrix4f lastSource = PhMatrix4f::Identity();
  float sinceStep = 0.0f;

  std::deque<StepUniform> pending;
  // What the last step run left on the GPU.
  uint32_t drawnSlot = 0;
  uint32_t drawnCount = 0;
  uint32_t seed = 0;
  // What `order` was sorted for. None: they are drawn oldest first.
  std::optional<KeysUniform> sortedFor;

  // ── The GPU's ─────────────────────────────────────────────────────────────
  std::unique_ptr<PhGpuBuffer> particles;
  std::unique_ptr<PhGpuBuffer> table;
  std::unique_ptr<PhGpuBuffer> order; // PhGpuSort's pairs
  bool tableStale = true;

  uint64_t lifeSteps() const {
    const float longest =
        std::max(settings->lifetime.x(), settings->lifetime.y());
    return static_cast<uint64_t>(
               std::ceil(std::max(longest, 0.0f) / PhParticleSystem::Step)) +
           1;
  }

  static uint64_t durationSteps(const Emitter &emitter) {
    return static_cast<uint64_t>(
        std::max(1.0, std::round(emitter.duration / PhParticleSystem::Step)));
  }

  double rateFor(const Emitter &emitter) const {
    return std::max(0.0, double(settings->rate) * double(emitter.rateScale));
  }

  // As if every step before `step` had been taken, with what has come of them
  // dead by now.
  void begin(uint64_t step, const Emitter &emitter) {
    const uint64_t period = durationSteps(emitter);
    emission = {0.0, 0, rateFor(emitter)};
    uint64_t bursts = step > 0 ? 1 : 0;
    if (emitter.loop)
      bursts = (step + period - 1) / period;
    else if (step > period)
      emission.setRate(period, 0.0);
    nextNumber = bursts * static_cast<uint64_t>(std::max(settings->burst, 0)) +
                 static_cast<uint64_t>(std::ceil(emission.at(step)));
    births.clear();
    pending.clear();
    planned = step;
    drawnCount = 0;
    overflowing = false;
    begun = true;
  }

  // Where the emitter and its source are at one end of a step.
  struct Place {
    PhMatrix4f emitter, source;
  };

  void planStep(const Emitter &emitter, const Place &from, const Place &to) {
    const PhParticleSettings &s = *settings;
    const uint64_t step = planned++;
    const uint64_t period = durationSteps(emitter);
    const bool emitting = emitter.loop || step < period;
    emission.setRate(step, emitting ? rateFor(emitter) : 0.0);

    const bool beginning = emitter.loop ? step % period == 0 : step == 0;
    const uint64_t burst =
        beginning ? static_cast<uint64_t>(std::max(s.burst, 0)) : 0;
    const double before = emission.at(step);
    const double after = emission.at(step + 1);
    const double first = std::ceil(before);
    const uint64_t born =
        burst + static_cast<uint64_t>(std::ceil(after) - first);

    while (!births.empty() && births.front().expires <= step)
      births.pop_front();
    const uint64_t firstNew = nextNumber;
    if (born > 0) {
      births.push_back({firstNew, step + lifeSteps()});
      nextNumber += born;
    }
    uint64_t oldest = births.empty() ? nextNumber : births.front().first;
    overflowing = nextNumber - oldest > capacity;
    if (overflowing)
      oldest = nextNumber - capacity;
    const auto count = static_cast<uint32_t>(nextNumber - oldest);

    StepUniform u{};
    std::memcpy(u.emitterFrom, from.emitter.data(), sizeof(u.emitterFrom));
    std::memcpy(u.emitterTo, to.emitter.data(), sizeof(u.emitterTo));
    std::memcpy(u.sourceFrom, from.source.data(), sizeof(u.sourceFrom));
    std::memcpy(u.sourceTo, to.source.data(), sizeof(u.sourceTo));
    u.range[0] = static_cast<uint32_t>(oldest);
    u.range[1] = static_cast<uint32_t>(oldest % capacity);
    u.range[2] = count;
    u.range[3] = capacity;
    u.born[0] =
        firstNew > oldest ? static_cast<uint32_t>(firstNew - oldest) : 0;
    u.born[1] =
        oldest > firstNew ? static_cast<uint32_t>(oldest - firstNew) : 0;
    u.born[2] = static_cast<uint32_t>(burst);
    u.born[3] = emitter.seed;
    const double through = after - before;
    u.timing[0] =
        through > 0.0 ? static_cast<float>((first - before) / through) : 0.0f;
    u.timing[1] = through > 0.0 ? static_cast<float>(1.0 / through) : 0.0f;
    u.timing[2] = static_cast<float>(PhParticleSystem::Step);
    u.timing[3] =
        static_cast<float>(static_cast<double>(step) * PhParticleSystem::Step);
    put(u.shape, s.shapeSize, static_cast<float>(s.shape));
    put(u.launch, s.speed * emitter.speedScale,
        PhVector2f(radians(s.spread), s.surfaceOnly ? 1.0f : 0.0f));
    put(u.body, s.lifetime, s.size);
    put(u.fall, s.gravity, std::max(s.drag, 0.0f));
    put(u.air, s.wind, s.turbulence);
    u.swirl[0] = std::max(s.turbulenceSize, 1e-3f);
    u.swirl[1] = s.turbulenceSpeed;
    u.swirl[2] = s.vortex;
    u.swirl[3] = s.attraction;
    put(u.colorA, s.color);
    put(u.colorB, s.colorTo);
    pending.push_back(u);
  }

  // Colour, size and speed over life, as the shaders read them.
  bool uploadTable(PhGpuDevice &device) {
    if (!tableStale && table)
      return true;
    std::array<float, size_t(kTableEntries) * kTableFloats> entries{};
    for (uint32_t i = 0; i < kTableEntries; ++i) {
      const float u = float(i) / float(kTableEntries - 1);
      const PhColor color = settings->colorOverLife.color(u);
      const auto along = [u](const PhAnimationChannel &curve) {
        return curve.empty() ? 1.0f : static_cast<float>(curve.evaluate(u));
      };
      float *entry = &entries[size_t(i) * kTableFloats];
      entry[0] = color.r;
      entry[1] = color.g;
      entry[2] = color.b;
      entry[3] = color.a;
      entry[4] = std::max(0.0f, along(settings->sizeOverLife));
      entry[5] = along(settings->speedOverLife);
    }
    if (!table) {
      auto made = device.newBuffer();
      made->setType(PhGpuBufferType::Storage);
      // Rewritten whole while draws of the last one may be in flight.
      made->setUsage(PhGpuBufferUsage::Stream);
      made->setSize(sizeof(entries));
      if (!made->create())
        return false;
      table = std::move(made);
    }
    tableStale = !table->update(bytesOf(entries));
    return !tableStale;
  }

  static bool ensureStorage(PhGpuDevice &device,
                            std::unique_ptr<PhGpuBuffer> &buffer,
                            uint32_t bytes) {
    if (buffer && buffer->size() == bytes)
      return true;
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(bytes);
    if (!made->create())
      return false;
    buffer = std::move(made);
    return true;
  }

  bool ensureGpu(PhGpuDevice &device) {
    return ensureStorage(device, particles,
                         static_cast<uint32_t>(capacity * sizeof(Particle))) &&
           uploadTable(device);
  }

  float sinceDrawn() const { return pending.empty() ? sinceStep : 0.0f; }
};

PhParticleSystem::PhParticleSystem() : _impl(std::make_unique<Impl>()) {
  setSettings(_impl->settings);
}

PhParticleSystem::~PhParticleSystem() = default;

void PhParticleSystem::setSettings(
    std::shared_ptr<const PhParticleSettings> settings) {
  if (!settings)
    settings = std::make_shared<const PhParticleSettings>();
  _impl->settings = std::move(settings);
  _impl->tableStale = true;
  const auto capacity = static_cast<uint32_t>(std::clamp(
      _impl->settings->maxParticles, 1, PhParticleSettings::MaxParticles));
  // Every place changes with the size.
  if (capacity != _impl->capacity)
    clear();
  _impl->capacity = capacity;
}

void PhParticleSystem::clear() {
  _impl->begun = false;
  _impl->pending.clear();
  _impl->births.clear();
  _impl->drawnCount = 0;
  _impl->sortedFor.reset();
  _impl->overflowing = false;
}

void PhParticleSystem::moveTo(double seconds, const Emitter &emitter) {
  seconds = std::max(0.0, seconds);
  const auto target =
      static_cast<uint64_t>(std::floor(seconds / Step + kSameMoment));
  const uint64_t window = _impl->lifeSteps();
  if (!_impl->begun || emitter.seed != _impl->seed || target < _impl->planned ||
      target - _impl->planned > window) {
    _impl->begin(target > window ? target - window : 0, emitter);
    _impl->lastTime = seconds;
    _impl->lastMatrix = emitter.matrix;
    _impl->lastSource = emitter.sourceMatrix;
    _impl->seed = emitter.seed;
  }

  // Where the emitter was in between is on the way from where it was.
  const double since = seconds - _impl->lastTime;
  const auto placeAt = [&](uint64_t step) {
    const double part =
        since > 0.0 ? (double(step) * Step - _impl->lastTime) / since : 1.0;
    const auto t = static_cast<float>(std::clamp(part, 0.0, 1.0));
    const auto between = [t](const PhMatrix4f &from, const PhMatrix4f &to) {
      return PhMatrix4f((1.0f - t) * from.toEigen() + t * to.toEigen());
    };
    return Impl::Place{between(_impl->lastMatrix, emitter.matrix),
                       between(_impl->lastSource, emitter.sourceMatrix)};
  };
  while (_impl->planned < target)
    _impl->planStep(emitter, placeAt(_impl->planned),
                    placeAt(_impl->planned + 1));
  _impl->lastTime = seconds;
  _impl->lastMatrix = emitter.matrix;
  _impl->lastSource = emitter.sourceMatrix;
  _impl->sinceStep = static_cast<float>(
      std::clamp(seconds - double(target) * Step, 0.0, Step));
}

bool PhParticleSystem::Source::isReady() const {
  switch (kind) {
  case Kind::None:
    return true;
  case Kind::Mesh:
    return vertices && triangles && count > 0;
  case Kind::Points:
    return points && count > 0;
  case Kind::Texture:
    return texture && texture->isValid() && sampler;
  }
  return false;
}

bool PhParticleSystem::prepare(const Source &source,
                               PhGpuCommandBuffer *given) {
  if (_impl->pending.empty() && (!_impl->tableStale || !_impl->particles))
    return true;
  PhGpuDevice *device = gpuDevice();
  if (!device || !_impl->ensureGpu(*device))
    return false;
  if (_impl->pending.empty())
    return true;

  using Kind = Source::Kind;
  const bool ready = source.isReady();
  const Kind kind = ready ? source.kind : Kind::None;
  PhGpuComputePipeline *pipeline = stepPipeline(*device, kind);
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  if (!pipeline || !commands)
    return false;
  PhGpuBuffer *const written[] = {_impl->particles.get()};
  std::vector<PhGpuBuffer *> read{_impl->table.get()};
  if (kind == Kind::Mesh)
    read.insert(read.end(), {source.vertices, source.triangles});
  else if (kind == Kind::Points)
    read.push_back(source.points);
  const bool linear =
      kind == Kind::Texture && phHoldsLinearLight(source.texture->format());
  uint64_t moved = 0;
  size_t taken = 0;
  for (; taken < _impl->pending.size() && taken < kMostSteps; ++taken) {
    StepUniform &step = _impl->pending[taken];
    const uint32_t count = step.range[2];
    if (taken >= kLeastSteps && moved + count > kParticlesPerFrame)
      break;
    if (count == 0)
      continue;
    step.source[0] = source.count;
    step.source[1] = ready ? 0 : 1;
    step.source[2] = source.byBrightness ? 1 : 0;
    step.source[3] = source.colored ? 1 : 0;
    step.sourcePicture[0] = linear ? 1 : 0;
    step.sourcePicture[1] = source.premultiplied ? 1 : 0;
    // A pass each: a step goes on from the last one's result.
    if (!commands->beginComputePass(written, true))
      return false;
    commands->bindComputePipeline(*pipeline);
    commands->bindComputeStorageBuffers(0, read);
    if (kind == Kind::Texture)
      commands->bindComputeSampler(0, *source.texture, *source.sampler);
    commands->pushComputeUniformData(0, bytesOf(step));
    commands->dispatch((count + kThreads - 1) / kThreads);
    commands->endComputePass();
    moved += count;
  }
  if (own && !own->submit(false))
    return false;
  const StepUniform &last = _impl->pending[taken - 1];
  _impl->drawnSlot = last.range[1];
  _impl->drawnCount = last.range[2];
  _impl->sortedFor.reset();
  _impl->pending.erase(_impl->pending.begin(),
                       _impl->pending.begin() + std::ptrdiff_t(taken));
  return true;
}

bool PhParticleSystem::isBehind() const { return !_impl->pending.empty(); }

bool PhParticleSystem::sort(PhGpuCommandBuffer &commands, const View &view) {
  if (_impl->settings->blend != PhParticleBlend::Alpha) {
    _impl->sortedFor.reset();
    return true;
  }
  if (_impl->drawnCount == 0 || !_impl->particles || !_impl->table)
    return true;
  KeysUniform u{};
  std::memcpy(u.model, view.model.data(), sizeof(u.model));
  Sight(view.viewProjection).write(u.eye, view.cameraPosition);
  u.range[0] = _impl->drawnSlot;
  u.range[1] = _impl->capacity;
  u.range[2] = _impl->drawnCount;
  u.timing[0] = _impl->sinceDrawn();
  // Another view from the same place, as a panorama's six are.
  if (_impl->sortedFor == u)
    return true;
  _impl->sortedFor.reset();
  PhGpuDevice *device = gpuDevice();
  PhGpuComputePipeline *pipeline = device ? keysPipeline(*device) : nullptr;
  if (!pipeline || !Impl::ensureStorage(*device, _impl->order,
                                        _impl->capacity * PhGpuSort::PairSize))
    return false;
  // In place, though the last view's draws may still read it: they come
  // before in the queue.
  PhGpuBuffer *const written[] = {_impl->order.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {_impl->particles.get(), _impl->table.get()};
  commands.bindComputePipeline(*pipeline);
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, bytesOf(u));
  commands.dispatch((_impl->drawnCount + kThreads - 1) / kThreads);
  commands.endComputePass();
  if (!PhGpuSort::sort(commands, *_impl->order, _impl->drawnCount))
    return false;
  _impl->sortedFor = u;
  return true;
}

void PhParticleSystem::draw(PhGpuCommandBuffer &commands, const View &view,
                            const Picture &picture) {
  if (_impl->drawnCount == 0 || !_impl->particles || !_impl->table ||
      view.viewportHeight <= 0.0f)
    return;
  const PhParticleSettings &s = *_impl->settings;
  const bool additive = s.blend == PhParticleBlend::Additive;
  const bool textured = picture.texture && picture.sampler;
  PhGpuSampler *const depthSampler =
      view.sceneDepth && s.softness > 0.0f ? PhSceneDepth::sampler() : nullptr;
  const bool soft = depthSampler != nullptr;
  PhGpuDevice *device = gpuDevice();
  PhGpuPipeline *pipeline =
      device
          ? drawPipeline(*device, {view.colorFormat, view.hasDepth,
                                   view.sampleCount, additive, textured, soft})
          : nullptr;
  if (!pipeline)
    return;

  // The camera's axes, whatever its projection and handedness: which way the
  // picture's right, up and depth lie in the world.
  const Eigen::Matrix4f vp = view.viewProjection.toEigen();
  const Eigen::Matrix4f inverse = vp.inverse();
  const auto unproject = [&](float x, float y, float z) {
    const Eigen::Vector4f p = inverse * Eigen::Vector4f(x, y, z, 1.0f);
    return Eigen::Vector3f(p.head<3>() / p.w());
  };
  const Eigen::Vector3f middle = unproject(0.0f, 0.0f, 0.5f);
  const Eigen::Vector3f right =
      (unproject(1.0f, 0.0f, 0.5f) - middle).normalized();
  const Eigen::Vector3f up =
      (unproject(0.0f, 1.0f, 0.5f) - middle).normalized();
  const Sight sight(view.viewProjection);
  const float modelScale = std::cbrt(
      std::abs(view.model.toEigen().topLeftCorner<3, 3>().determinant()));

  DrawUniform u{};
  std::memcpy(u.viewProjection, view.viewProjection.data(),
              sizeof(u.viewProjection));
  std::memcpy(u.model, view.model.data(), sizeof(u.model));
  put(u.right, PhVector3f(right), view.sizeScale * modelScale);
  put(u.up, PhVector3f(up),
      2.0f /
          (std::max(vp.row(1).head<3>().norm(), 1e-6f) * view.viewportHeight));
  sight.write(u.eye, view.cameraPosition);
  put(u.away, PhVector3f(sight.forward),
      -sight.forward.dot(view.cameraPosition.toEigen()));
  u.range[0] = _impl->drawnSlot;
  u.range[1] = _impl->capacity;
  u.range[2] = _impl->seed;
  u.range[3] = _impl->sortedFor ? 1 : 0;
  u.looks[0] = _impl->sinceDrawn();
  u.looks[1] = s.facing == PhParticleFacing::Stretched
                   ? std::max(s.stretch, 0.0f)
                   : -1.0f;
  u.looks[2] = std::max(s.brightness, 0.0f);
  u.looks[3] = s.sheetRate;
  put(u.turning, PhVector2f(radians(s.rotation.x()), radians(s.rotation.y())),
      PhVector2f(radians(s.spin.x()), radians(s.spin.y())));
  put(u.tint, view.tint);
  u.sheet[0] = textured ? static_cast<float>(std::max(s.sheetColumns, 1)) : 1;
  u.sheet[1] = textured ? static_cast<float>(std::max(s.sheetRows, 1)) : 1;

  const float look[8] = {
      additive ? 1.0f : 0.0f,
      textured && phHoldsLinearLight(picture.texture->format()) ? 1.0f : 0.0f,
      picture.premultiplied ? 1.0f : 0.0f,
      phHoldsLinearLight(view.colorFormat) ? 0.0f : 1.0f,
      soft ? 1.0f / s.softness : 0.0f};

  commands.bindGraphicsPipeline(*pipeline);
  commands.pushVertexUniformData(0, bytesOf(u));
  commands.pushFragmentUniformData(0, bytesOf(look));
  // Unsorted, the table stands in for the order, never read.
  PhGpuBuffer *const buffers[] = {_impl->particles.get(), _impl->table.get(),
                                  _impl->sortedFor ? _impl->order.get()
                                                   : _impl->table.get()};
  commands.bindVertexStorageBuffers(0, buffers);
  if (textured)
    commands.bindFragmentSampler(0, *picture.texture, *picture.sampler);
  if (soft)
    commands.bindFragmentSampler(textured ? 1 : 0, *view.sceneDepth,
                                 *depthSampler);
  // Six vertices each rather than an instance each: many GPUs fill their
  // vertex batches from one instance at a time.
  commands.draw(_impl->drawnCount * 6);
}

uint32_t PhParticleSystem::liveCount() const { return _impl->drawnCount; }

bool PhParticleSystem::isOverflowing() const { return _impl->overflowing; }

std::vector<PhParticleSystem::Particle> PhParticleSystem::read() const {
  std::vector<Particle> alive;
  std::vector<uint8_t> bytes;
  if (_impl->drawnCount == 0 || !_impl->particles ||
      !_impl->particles->read(bytes))
    return alive;
  for (uint32_t i = 0; i < _impl->drawnCount; ++i) {
    Particle particle;
    const size_t slot = (size_t(_impl->drawnSlot) + i) % _impl->capacity;
    std::memcpy(&particle, bytes.data() + slot * sizeof(Particle),
                sizeof(Particle));
    if (particle.age < particle.life)
      alive.push_back(particle);
  }
  return alive;
}

void PhParticleSystem::release() {
  clear();
  _impl->particles.reset();
  _impl->table.reset();
  _impl->order.reset();
  _impl->tableStale = true;
}

PH_REGISTRATION {
  PhEnum<PhParticleShape>("ParticleShape")
      .module("Render")
      .value("Point", PhParticleShape::Point)
      .value("Sphere", PhParticleShape::Sphere)
      .value("Box", PhParticleShape::Box)
      .value("Cone", PhParticleShape::Cone)
      .value("Circle", PhParticleShape::Circle)
      .value("Line", PhParticleShape::Line);

  PhEnum<PhParticleFacing>("ParticleFacing")
      .module("Render")
      .value("Billboard", PhParticleFacing::Billboard)
      .value("Stretched", PhParticleFacing::Stretched);

  PhEnum<PhParticleBlend>("ParticleBlend")
      .module("Render")
      .value("Additive", PhParticleBlend::Additive)
      .value("Alpha", PhParticleBlend::Alpha);
}
