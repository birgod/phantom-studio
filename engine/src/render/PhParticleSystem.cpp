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
#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhFog.hpp"
#include "render/PhGpuSort.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhParticleEntries.hpp"
#include "render/PhPointGrid.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhSight.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace {

constexpr uint32_t kTableEntries = 64;
constexpr uint32_t kTableFloats = 8;
constexpr uint32_t kThreads = 64;
// Kept of the way each particle came: enough to bend smoothly, and each costs
// two vertices of every particle's.
constexpr uint32_t kTrailPoints = 16;
constexpr uint32_t kTrailPointBytes = 12;
// Of a ribbon from each particle to the next: kSteps in the shader.
constexpr uint32_t kRibbonSteps = 8;
// What one frame may take on: catching up after a seek must not hold the
// picture for seconds.
constexpr uint64_t kParticlesPerFrame = 8'000'000;
constexpr size_t kLeastSteps = 4;
constexpr size_t kMostSteps = 240;
// How many of them one costs that looks for those near it.
constexpr uint64_t kFlockingCost = 16;
// And one of a liquid.
constexpr uint64_t kLiquidCost = 64;
// How often in a step those of a liquid push one another. Each push reaches as
// far as they notice one another, so a deep one gives way a little.
constexpr int kLiquidRounds = 4;
// And in one that many are born in at once, in one another's place.
constexpr int kLiquidRoundsAtBurst = 32;
// How much of what would do for each by itself a round pushes: many do so at
// once, and above 0.75 they throw one another ever farther.
constexpr float kLiquidPush = 0.7f;
// How far a liquid may fall in a step from rest, of what is between two.
constexpr double kFallInStep = 0.035;
// particle_liquid.comp.hlsl's.
constexpr uint32_t kNearBytes = 192;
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
  uint32_t trail[4];
  uint32_t met[2];
  float rebound[2];
  float meeting[4];
  uint32_t pulled[4];
  float flocking[4];
  float cruising[4];
};
static_assert(sizeof(StepUniform) == 560);
// ⚠️ SDL's Vulkan driver shows a shader the first 4096 bytes of a uniform
// block: a graph's textures and values follow.
static_assert(sizeof(StepUniform) + 16 + 16 * PhShaderGraphProgram::MaxValues <=
              4096);

struct LiquidUniform {
  uint32_t range[4];
  uint32_t counts[4];
  float liquid[4];
  float meeting[4];
  uint32_t trail[4];
  float round[4];
};
static_assert(sizeof(LiquidUniform) == 96);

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
  float trail[4];
  uint32_t band[4];
};
static_assert(sizeof(DrawUniform) == 304);

struct KeysUniform {
  float model[16];
  float eye[4];
  uint32_t range[4];
  float timing[4];
  bool operator==(const KeysUniform &) const = default;
};
static_assert(sizeof(KeysUniform) == 112);

struct PlaceUniform {
  float model[16];
  uint32_t range[4];
  float looks[4];
  float turning[4];
  float tint[4];
  bool operator==(const PlaceUniform &) const = default;
};
static_assert(sizeof(PlaceUniform) == 128);

struct PointsUniform {
  uint32_t range[4];
  float looks[4];
  bool operator==(const PointsUniform &) const = default;
};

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

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

// What a draw makes of them, each a vertex shader of its own.
enum class Form { Pictures, Trails, Ribbon };
constexpr const char *kForms[] = {"particle", "particle_trail",
                                  "particle_ribbon"};

struct DrawKey {
  Form form;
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
  // The graphs', by the names of their shaders.
  std::map<std::string, std::shared_ptr<PhGpuComputePipeline>> graphSteps;
  std::unique_ptr<PhGpuComputePipeline> keys;
  std::unique_ptr<PhGpuComputePipeline> place;
  std::unique_ptr<PhGpuComputePipeline> points;
  std::array<std::unique_ptr<PhGpuComputePipeline>, 4> liquid;
  // [form][textured][soft]
  std::array<std::array<std::array<std::unique_ptr<PhGpuShader>, 2>, 2>, 3>
      shaders;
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
    dropped.graphSteps.clear();
    dropped.keys.reset();
    dropped.place.reset();
    dropped.points.reset();
    for (auto &pass : dropped.liquid)
      pass.reset();
    dropped.draws.clear();
    dropped.shaders = {};
    dropped.teardownServer = nullptr;
  });
}

std::string stepShader(const std::string &name,
                       PhParticleSystem::Source::Kind kind) {
  return name +
         PhShaderGraphProgram::ParticleForms[static_cast<size_t>(kind)].name;
}

std::unique_ptr<PhGpuComputePipeline>
makeStep(PhGpuDevice &device, const std::string &shader,
         PhParticleSystem::Source::Kind kind, size_t textures) {
  using Kind = PhParticleSystem::Source::Kind;
  PhGpuComputePipeline::Desc desc;
  desc.path = stepShader(shader, kind) + ".comp.spv";
  // The table over life, the colliders, the forces, the grid's two, the fields.
  desc.readOnlyStorageBuffers = kind == Kind::Mesh     ? 8
                                : kind == Kind::Points ? 7
                                                       : 6;
  desc.samplers =
      static_cast<uint32_t>(textures) + (kind == Kind::Texture ? 1 : 0);
  desc.readWriteStorageBuffers = 2;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = device.newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  return made;
}

PhGpuComputePipeline *stepPipeline(PhGpuDevice &device,
                                   PhParticleSystem::Source::Kind kind) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.steps[static_cast<size_t>(kind)];
  if (!slot) {
    dropAtTeardown(cache);
    slot = makeStep(device, "exe://shader/particles", kind, 0);
  }
  return slot.get();
}

// With what a graph says in it. The caller's, too: the graph may let go of it
// meanwhile.
std::shared_ptr<PhGpuComputePipeline>
stepPipeline(PhGpuDevice &device, PhParticleSystem::Source::Kind kind,
             const PhShaderGraphProgram &program) {
  PipelineCache &cache = pipelineCache();
  const std::string name = stepShader(program.shader, kind);
  {
    std::lock_guard lock(cache.mutex);
    if (const auto found = cache.graphSteps.find(name);
        found != cache.graphSteps.end())
      return found->second;
    dropAtTeardown(cache);
  }
  // Without the lock: a driver may take long over one, and those who have
  // theirs are not to wait for it.
  std::shared_ptr<PhGpuComputePipeline> made =
      makeStep(device, program.shader, kind, program.textures.size());
  std::lock_guard lock(cache.mutex);
  // One that would not is kept too, not to be tried every frame.
  return cache.graphSteps.try_emplace(name, std::move(made)).first->second;
}

// One that reads the particles and the table and writes something of each.
PhGpuComputePipeline *
readingPipeline(PhGpuDevice &device,
                std::unique_ptr<PhGpuComputePipeline> PipelineCache::*slot,
                const char *path) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (cache.*slot)
    return (cache.*slot).get();
  dropAtTeardown(cache);
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = path;
  desc.readOnlyStorageBuffers = 2;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  cache.*slot = std::move(made);
  return (cache.*slot).get();
}

// Of a liquid's rounds, and what comes after them.
enum class LiquidPass { Find, Press, Push, End };

PhGpuComputePipeline *liquidPipeline(PhGpuDevice &device, LiquidPass pass) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.liquid[static_cast<size_t>(pass)];
  if (slot)
    return slot.get();
  dropAtTeardown(cache);
  constexpr const char *kPasses[] = {"_find", "", "_push", "_end"};
  PhGpuComputePipeline::Desc desc;
  desc.path = std::string("exe://shader/particle_liquid") +
              kPasses[static_cast<size_t>(pass)] + ".comp.spv";
  constexpr uint32_t kRead[] = {2, 4, 7, 3};
  constexpr uint32_t kWritten[] = {2, 1, 1, 2};
  desc.readOnlyStorageBuffers = kRead[static_cast<size_t>(pass)];
  desc.readWriteStorageBuffers = kWritten[static_cast<size_t>(pass)];
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = device.newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

PhGpuPipeline *drawPipeline(PhGpuDevice &device, const DrawKey &key) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.draws[key];
  if (slot)
    return slot.get();
  dropAtTeardown(cache);
  auto &shader =
      cache.shaders[static_cast<size_t>(key.form)][key.textured][key.soft];
  if (!shader) {
    auto made = device.newShader();
    if (!made->loadVertexBytecodeFromFile(
            std::string("exe://shader/") +
            kForms[static_cast<size_t>(key.form)] + ".vert.spv") ||
        !made->loadFragmentBytecodeFromFile(
            std::string("exe://shader/particle") +
            (key.textured ? "_textured" : "") + (key.soft ? "_soft" : "") +
            ".frag.spv"))
      return nullptr;
    made->setVertexUniformBufferCount(2);
    made->setVertexStorageBufferCount(key.form == Form::Ribbon ? 2 : 3);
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

// Of a liquid, the shorter the nearer together they lie: what they fall in one
// is to be little of that, or they end up in one another's place faster than
// they can push themselves out of it.
double stepOf(const PhParticleSettings &settings) {
  if (!settings.isLiquid())
    return PhParticleSystem::Step;
  const double most = std::sqrt(kFallInStep * settings.liquidSpacing / 9.8);
  return PhParticleSystem::Step /
         std::clamp(std::ceil(PhParticleSystem::Step / most), 1.0, 8.0);
}

// How many have come after `steps`, all from one rate since `from`. Computed
// from there rather than summed, so that every way to a step agrees on it.
struct Emission {
  double base = 0.0;
  uint64_t from = 0;
  double rate = 0.0;

  double seconds = PhParticleSystem::Step; // of a step

  double at(uint64_t step) const {
    return base + rate * static_cast<double>(step - from) * seconds;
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
  double stepSeconds = Step;
  Graph graph;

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
  // What they run into: where it was at the end of the last step decided, and
  // from there to the time asked for as the steps are told.
  std::vector<Collider> lastColliders;
  std::vector<PhColliderEntry> meets;
  bool meetsStale = true;
  // And what moves them, the same way.
  std::vector<Force> lastForces;
  std::vector<PhForceEntry> pulls;
  bool pullsStale = true;

  struct Planned {
    StepUniform step{};
    std::optional<LiquidUniform> liquid;
    int rounds = 0; // of the liquid's
  };
  std::deque<Planned> pending;
  // What the last step run left on the GPU.
  uint32_t drawnSlot = 0;
  uint32_t drawnCount = 0;
  uint32_t seed = 0;
  // What `order` was sorted for. None: they are drawn oldest first.
  std::optional<KeysUniform> sortedFor;
  // What `placed` holds, and how many times it has changed.
  std::optional<PlaceUniform> placedFor;
  uint64_t placedVersion = 0;
  // What `points` holds, and what `links` were found for.
  std::optional<PointsUniform> pointsFor;
  std::optional<PointsUniform> linkedFor;

  // ── The GPU's ─────────────────────────────────────────────────────────────
  std::unique_ptr<PhGpuBuffer> particles;
  std::unique_ptr<PhGpuBuffer> trails;
  std::unique_ptr<PhGpuBuffer> trailQuads; // the indices of one trail's
  std::unique_ptr<PhGpuBuffer> table;
  std::unique_ptr<PhGpuBuffer> colliders; // PhColliderEntry
  std::unique_ptr<PhGpuBuffer> forces;    // PhForceEntry
  PhFieldBuffer fields;                   // of the meshes among both
  // Of those alive before a step, and of a liquid's after it.
  PhPointGrid grid;
  // Where a liquid's are while they push one another, by turns.
  std::array<std::unique_ptr<PhGpuBuffer>, 2> pushed;
  std::unique_ptr<PhGpuBuffer> nearOnes; // which are near each
  std::unique_ptr<PhGpuBuffer> order;    // PhGpuSort's pairs
  std::unique_ptr<PhGpuBuffer> placed;   // PhMeshPlacements
  std::unique_ptr<PhGpuBuffer> points;   // PhGpuPoint
  PhPointLinks links;
  bool tableStale = true;

  // How long something of one can be seen.
  uint64_t lifeSteps() const {
    const float longest =
        std::max(settings->lifetime.x(), settings->lifetime.y()) +
        settings->trail;
    return static_cast<uint64_t>(
               std::ceil(std::max(longest, 0.0f) / stepSeconds)) +
           1;
  }

  uint32_t trailPoints() const {
    return settings->trail > 0.0f ? kTrailPoints : 0;
  }
  // From each point of a trail to the next: as many as reach its end.
  uint64_t trailSteps() const {
    return std::max<uint64_t>(
        1, static_cast<uint64_t>(std::ceil(settings->trail / stepSeconds /
                                           double(kTrailPoints - 1))));
  }

  uint64_t durationSteps(const Emitter &emitter) const {
    return static_cast<uint64_t>(
        std::max(1.0, std::round(emitter.duration / stepSeconds)));
  }

  double rateFor(const Emitter &emitter) const {
    return std::max(0.0, double(settings->rate) * double(emitter.rateScale));
  }

  // As if every step before `step` had been taken, with what has come of them
  // dead by now.
  void begin(uint64_t step, const Emitter &emitter) {
    const uint64_t period = durationSteps(emitter);
    emission = {0.0, 0, rateFor(emitter), stepSeconds};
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
    // Of the colliders' and the forces' way to where they are now.
    float part = 0.0f;
  };

  // The last step decided ends `part` of their way to where they are now.
  template <typename T>
  static void leave(std::vector<T> &last, std::span<const T> now, float part) {
    std::vector<T> left(now.begin(), now.end());
    for (T &each : left) {
      const Eigen::Matrix4f before = phPlaceBefore(last, each);
      each.matrix.toEigen() =
          Eigen::Matrix4f(before + part * (each.matrix.toEigen() - before));
    }
    last = std::move(left);
  }
  // True when they are others than `held`, which they then are.
  template <typename T>
  static bool renew(std::vector<T> &held, std::vector<T> entries) {
    if (entries.size() == held.size() &&
        (entries.empty() || std::memcmp(entries.data(), held.data(),
                                        entries.size() * sizeof(T)) == 0))
      return false;
    held = std::move(entries);
    return true;
  }

  std::span<const Collider> shownColliders(const Emitter &emitter) const {
    return std::span(emitter.colliders)
        .first(std::min(emitter.colliders.size(),
                        settings->collision == PhParticleCollision::None
                            ? size_t(0)
                            : MaxColliders));
  }
  // Those left of an earlier time meet them where they were at its end.
  void setColliders(const Emitter &emitter) {
    for (Planned &planned : pending) {
      planned.step.meeting[0] = planned.step.meeting[1] = 0.0f;
      if (planned.liquid)
        planned.liquid->meeting[0] = 0.0f;
    }
    const auto shown = shownColliders(emitter);
    std::vector<PhColliderEntry> entries;
    entries.reserve(shown.size());
    for (const Collider &collider : shown)
      if (const auto entry = phEntryOf(
              collider, phPlaceBefore(lastColliders, collider), fields))
        entries.push_back(*entry);
    meetsStale |= renew(meets, std::move(entries));
  }

  static std::span<const Force> shownForces(const Emitter &emitter) {
    return std::span(emitter.forces)
        .first(std::min(emitter.forces.size(), MaxForces));
  }
  // As setColliders, and after it.
  void setForces(const Emitter &emitter) {
    std::vector<PhForceEntry> entries;
    for (const Force &each : shownForces(emitter))
      if (const auto entry =
              phEntryOf(each, phPlaceBefore(lastForces, each), fields))
        entries.push_back(*entry);
    pullsStale |= renew(pulls, std::move(entries));
  }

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
    u.timing[2] = static_cast<float>(stepSeconds);
    u.timing[3] = static_cast<float>(static_cast<double>(step) * stepSeconds);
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
    u.trail[0] = trailPoints();
    const uint64_t every = trailSteps();
    u.trail[1] = (step + 1) % every == 0
                     ? static_cast<uint32_t>((step + 1) / every % kTrailPoints)
                     : kTrailPoints;
    u.met[1] = s.collision == PhParticleCollision::Die ? 1 : 0;
    u.rebound[0] = std::clamp(s.bounce, 0.0f, 1.0f);
    u.rebound[1] = std::max(s.friction, 0.0f);
    u.meeting[0] = from.part;
    u.meeting[1] = static_cast<float>((to.part - from.part) / stepSeconds);
    u.meeting[2] = 0.5f * std::max(s.collisionSize * emitter.metres, 0.0f);
    u.pulled[1] = s.isFlocking() ? 1 : 0;
    u.flocking[0] = s.neighborDistance;
    u.flocking[1] = s.repulsion;
    u.flocking[2] = s.cohesion;
    u.flocking[3] = std::max(s.alignment, 0.0f);
    u.cruising[0] = std::max(s.cruiseSpeed, 0.0f);
    // Not at once: what pushes them is to be seen.
    u.cruising[1] = 2.0f;
    u.cruising[2] = std::max(s.returnStrength, 0.0f);
    u.cruising[3] =
        2.0f * std::max(s.returnDamping, 0.0f) * std::sqrt(u.cruising[2]);
    Planned &planned = pending.emplace_back();
    planned.step = u;
    if (!s.isLiquid())
      return;
    LiquidUniform &l = planned.liquid.emplace();
    l.range[0] = u.range[1];
    l.range[1] = u.range[3];
    l.range[2] = u.range[2];
    l.range[3] = emitter.seed;
    l.liquid[0] = 2.0f * s.liquidSpacing;
    l.liquid[1] = u.timing[2];
    l.liquid[2] = 1.0f - std::exp(-std::max(s.viscosity, 0.0f) * u.timing[2]);
    l.liquid[3] = std::max(s.surfaceTension, 0.0f);
    l.meeting[0] = to.part;
    l.meeting[1] = u.meeting[2];
    l.meeting[2] = u.rebound[1];
    l.meeting[3] = std::max(emitter.metres, 1e-6f);
    planned.rounds = burst > 0 ? kLiquidRoundsAtBurst : kLiquidRounds;
    std::copy_n(u.trail, 4, l.trail);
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
    placedFor.reset();
    pointsFor.reset();
    linkedFor.reset();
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
           // The steps bind it whether or not they keep anything.
           ensureStorage(device, trails,
                         std::max(capacity * trailPoints(), 1u) *
                             kTrailPointBytes) &&
           upload(device, colliders, meets, meetsStale, MaxColliders) &&
           upload(device, forces, pulls, pullsStale, MaxForces) &&
           fields.upload(device) && uploadTable(device);
  }

  // The first `count` as points at the moment drawn.
  PointsUniform pointsUpTo(uint32_t count) const {
    PointsUniform u{};
    u.range[0] = drawnSlot;
    u.range[1] = capacity;
    u.range[2] = count;
    u.looks[0] = sinceDrawn();
    return u;
  }
  // With room for so many, for the buffer to stay the same as more are born.
  // Has those of a liquid keep out of one another's way, after a step.
  bool settle(PhGpuDevice &device, PhGpuCommandBuffer &commands,
              LiquidUniform u, int rounds);
  bool writePoints(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                   const PointsUniform &u, uint32_t room);

  template <typename T>
  static bool upload(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
                     const std::vector<T> &entries, bool &stale, size_t most) {
    if (!buffer) {
      auto made = device.newBuffer();
      made->setType(PhGpuBufferType::Storage);
      made->setUsage(PhGpuBufferUsage::Stream);
      made->setSize(static_cast<uint32_t>(most * sizeof(T)));
      if (!made->create())
        return false;
      buffer = std::move(made);
      stale = true;
    }
    if (stale && !entries.empty() &&
        !buffer->update(
            PhByteArray(reinterpret_cast<const uint8_t *>(entries.data()),
                        entries.size() * sizeof(T))))
      return false;
    stale = false;
    return true;
  }

  // A quad from each point of a trail to the next, two vertices a point: the
  // particle's own place, then the points kept.
  bool ensureTrailQuads(PhGpuDevice &device) {
    if (trailQuads)
      return true;
    std::array<uint32_t, size_t(kTrailPoints) * 6> indices;
    for (uint32_t i = 0; i < kTrailPoints; ++i) {
      const uint32_t first = i * 2;
      const uint32_t quad[6] = {first,     first + 1, first + 2,
                                first + 2, first + 1, first + 3};
      std::ranges::copy(quad, indices.begin() + size_t(i) * 6);
    }
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Index);
    made->setSize(sizeof(indices));
    if (!made->create() || !made->update(bytesOf(indices)))
      return false;
    trailQuads = std::move(made);
    return true;
  }

  float sinceDrawn() const { return pending.empty() ? sinceStep : 0.0f; }

  struct Bound {
    PhGpuTexture *texture;
    PhGpuSampler *sampler;
  };
  // What the graph's shader takes after the step's own `block`, and its
  // textures, which `graph` and the white one keep.
  std::vector<Bound> bindGraph(std::vector<uint8_t> &block) const {
    std::vector<Bound> bound;
    const PhShaderGraphProgram *program = graph.program.get();
    if (!program)
      return bound;
    static const PhShaderGraphInputs::Given kNothing;
    const auto &given = graph.given ? *graph.given : kNothing;
    int32_t bits[4] = {};
    for (size_t slot = 0; slot < program->textures.size(); ++slot) {
      auto texture = given.texture(program->textures[slot].name);
      if (texture && texture->isGpuReady() && texture->gpuTexture() &&
          texture->gpuSampler()) {
        const int32_t bit = 1 << slot;
        bits[0] |= bit;
        if (phHoldsLinearLight(texture->gpuTexture()->format()))
          bits[1] |= bit;
        if (texture->isPremultiplied())
          bits[2] |= bit;
      } else {
        texture = PhSurfaceMaterial3dResource::whiteTexture();
      }
      if (texture && texture->gpuTexture() && texture->gpuSampler())
        bound.push_back({texture->gpuTexture(), texture->gpuSampler()});
    }
    const auto append = [&block](const void *data, size_t size) {
      const auto *bytes = static_cast<const uint8_t *>(data);
      block.insert(block.end(), bytes, bytes + size);
    };
    append(bits, sizeof(bits));
    for (const auto &value : given.valuesFor(*program))
      append(value.data(), sizeof(value));
    return bound;
  }
};

PhParticleSystem::PhParticleSystem() : _impl(std::make_unique<Impl>()) {
  setSettings(_impl->settings);
}

PhParticleSystem::~PhParticleSystem() = default;

void PhParticleSystem::setSettings(
    std::shared_ptr<const PhParticleSettings> settings) {
  if (!settings)
    settings = std::make_shared<const PhParticleSettings>();
  // What was kept is of other moments.
  const double step = stepOf(*settings);
  if (settings->trail != _impl->settings->trail || step != _impl->stepSeconds)
    clear();
  _impl->stepSeconds = step;
  _impl->settings = std::move(settings);
  _impl->tableStale = true;
  _impl->pointsFor.reset();
  _impl->linkedFor.reset();
  const auto capacity = static_cast<uint32_t>(std::clamp(
      _impl->settings->maxParticles, 1, PhParticleSettings::MaxParticles));
  // Every place changes with the size.
  if (capacity != _impl->capacity)
    clear();
  _impl->capacity = capacity;
}

void PhParticleSystem::setGraph(Graph graph) {
  if (graph.program &&
      graph.program->shading != PhShaderGraphProgram::Shading::Particles)
    graph = {};
  _impl->graph = std::move(graph);
}

void PhParticleSystem::prepareGraph(const PhShaderGraphProgram &program) {
  PhGpuDevice *device = gpuDevice();
  if (!device || program.shading != PhShaderGraphProgram::Shading::Particles)
    return;
  // Side by side: a driver takes a good part of a second over each, and an edit
  // is seen when the last is there.
  std::vector<std::future<void>> making;
  for (size_t kind = 0; kind < program.ParticleForms.size(); ++kind)
    making.push_back(std::async(std::launch::async, [&, kind] {
      stepPipeline(*device, static_cast<Source::Kind>(kind), program);
    }));
  for (auto &each : making)
    each.get();
}

void PhParticleSystem::dropGraph(const std::string &shader) {
  std::vector<std::shared_ptr<PhGpuComputePipeline>> dropped;
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  for (const auto &form : PhShaderGraphProgram::ParticleForms)
    if (auto held = cache.graphSteps.extract(shader + form.name))
      dropped.push_back(std::move(held.mapped()));
}

void PhParticleSystem::clear() {
  _impl->begun = false;
  _impl->pending.clear();
  _impl->births.clear();
  _impl->drawnCount = 0;
  _impl->lastColliders.clear();
  _impl->lastForces.clear();
  _impl->sortedFor.reset();
  _impl->placedFor.reset();
  _impl->pointsFor.reset();
  _impl->linkedFor.reset();
  _impl->overflowing = false;
  _impl->links.clear();
}

void PhParticleSystem::moveTo(double seconds, const Emitter &emitter) {
  seconds = std::max(0.0, seconds);
  const auto target = static_cast<uint64_t>(
      std::floor(seconds / _impl->stepSeconds + kSameMoment));
  const uint64_t window = _impl->lifeSteps();
  const bool anew = !_impl->begun || emitter.seed != _impl->seed ||
                    target < _impl->planned || target - _impl->planned > window;
  if (anew) {
    _impl->begin(target > window ? target - window : 0, emitter);
    _impl->lastColliders.clear();
    _impl->lastForces.clear();
    _impl->lastTime = seconds;
    _impl->lastMatrix = emitter.matrix;
    _impl->lastSource = emitter.sourceMatrix;
    _impl->seed = emitter.seed;
  }

  phHoldFields(_impl->fields, _impl->shownColliders(emitter),
               Impl::shownForces(emitter));
  _impl->setColliders(emitter);
  _impl->setForces(emitter);
  const double met = double(_impl->planned) * _impl->stepSeconds;
  const auto partAt = [&](uint64_t step) {
    return seconds > met ? static_cast<float>(std::clamp(
                               (double(step) * _impl->stepSeconds - met) /
                                   (seconds - met),
                               0.0, 1.0))
                         : 1.0f;
  };

  // Where the emitter was in between is on the way from where it was.
  const double since = seconds - _impl->lastTime;
  const auto placeAt = [&](uint64_t step) {
    const double part =
        since > 0.0
            ? (double(step) * _impl->stepSeconds - _impl->lastTime) / since
            : 1.0;
    const auto t = static_cast<float>(std::clamp(part, 0.0, 1.0));
    const auto between = [t](const PhMatrix4f &from, const PhMatrix4f &to) {
      return PhMatrix4f((1.0f - t) * from.toEigen() + t * to.toEigen());
    };
    return Impl::Place{between(_impl->lastMatrix, emitter.matrix),
                       between(_impl->lastSource, emitter.sourceMatrix),
                       partAt(step)};
  };
  // Where they all are as it begins is where they come from, too.
  const bool leaves = anew || _impl->planned < target;
  while (_impl->planned < target)
    _impl->planStep(emitter, placeAt(_impl->planned),
                    placeAt(_impl->planned + 1));
  if (leaves) {
    Impl::leave(_impl->lastColliders, _impl->shownColliders(emitter),
                partAt(target));
    Impl::leave(_impl->lastForces, Impl::shownForces(emitter), partAt(target));
  }
  _impl->lastTime = seconds;
  _impl->lastMatrix = emitter.matrix;
  _impl->lastSource = emitter.sourceMatrix;
  _impl->sinceStep = static_cast<float>(std::clamp(
      seconds - double(target) * _impl->stepSeconds, 0.0, _impl->stepSeconds));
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
  const PhShaderGraphProgram *const program = _impl->graph.program.get();
  const std::shared_ptr<PhGpuComputePipeline> graphed =
      program ? stepPipeline(*device, kind, *program) : nullptr;
  PhGpuComputePipeline *const pipeline =
      program ? graphed.get() : stepPipeline(*device, kind);
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  if (!pipeline || !commands)
    return false;
  // The step's block, and what the graph is given after it.
  std::vector<uint8_t> block(sizeof(StepUniform));
  const std::vector<Impl::Bound> textures = _impl->bindGraph(block);
  PhGpuBuffer *const written[] = {_impl->particles.get(), _impl->trails.get()};
  std::vector<PhGpuBuffer *> read{_impl->table.get()};
  if (kind == Kind::Mesh)
    read.insert(read.end(), {source.vertices, source.triangles});
  else if (kind == Kind::Points)
    read.push_back(source.points);
  read.insert(read.end(), {_impl->colliders.get(), _impl->forces.get()});
  // The grid's two, made anew for each step. Without one the table stands in.
  const size_t grid = read.size();
  read.insert(read.end(), 2, _impl->table.get());
  read.push_back(_impl->fields.buffer());
  const std::span<PhGpuBuffer *> gridded = std::span(read).subspan(grid, 2);
  const bool linear =
      kind == Kind::Texture && phHoldsLinearLight(source.texture->format());
  if (!_impl->fields.write(*commands))
    return false;
  uint64_t moved = 0;
  size_t taken = 0;
  // Of shorter steps as many more: what a frame shows is as long.
  const auto parts =
      static_cast<size_t>(std::lround(Step / _impl->stepSeconds));
  for (; taken < _impl->pending.size() && taken < kMostSteps * parts; ++taken) {
    StepUniform &step = _impl->pending[taken].step;
    const auto &liquid = _impl->pending[taken].liquid;
    const uint32_t count = step.range[2];
    // Those that were there before it.
    const uint32_t old = std::min(step.born[0], count);
    const bool flocking = step.pulled[1] != 0 && old > 1;
    const uint64_t cost = count * (1 + (flocking ? kFlockingCost : 0) +
                                   (liquid ? kLiquidCost : 0));
    if (taken >= kLeastSteps * parts && moved + cost > kParticlesPerFrame)
      break;
    if (count == 0)
      continue;
    step.source[0] = source.count;
    step.source[1] = ready ? 0 : 1;
    step.source[2] = source.byBrightness ? 1 : 0;
    step.source[3] = source.colored ? 1 : 0;
    step.sourcePicture[2] = source.layout == PhPointLayout::Full ? 1 : 0;
    step.sourcePicture[0] = linear ? 1 : 0;
    step.sourcePicture[1] = source.premultiplied ? 1 : 0;
    step.met[0] = static_cast<uint32_t>(_impl->meets.size());
    step.pulled[0] = static_cast<uint32_t>(_impl->pulls.size());
    step.pulled[1] = flocking ? 1 : 0;
    if (flocking) {
      PhPointGrid::Source alive;
      alive.buffer = _impl->particles.get();
      alive.particles = true;
      alive.first = step.range[1];
      alive.slots = step.range[3];
      alive.count = old;
      if (!_impl->grid.build(*commands, alive, step.flocking[0],
                             _impl->capacity))
        return false;
      gridded[0] = _impl->grid.points();
      gridded[1] = _impl->grid.places();
      step.pulled[2] = _impl->grid.placeMask();
    }
    // A pass each: a step goes on from the last one's result.
    if (!commands->beginComputePass(written, true))
      return false;
    commands->bindComputePipeline(*pipeline);
    commands->bindComputeStorageBuffers(0, read);
    uint32_t slot = 0;
    for (const auto &[texture, sampler] : textures)
      commands->bindComputeSampler(slot++, *texture, *sampler);
    if (kind == Kind::Texture)
      commands->bindComputeSampler(slot, *source.texture, *source.sampler);
    std::memcpy(block.data(), &step, sizeof(step));
    commands->pushComputeUniformData(0,
                                     PhByteArray(block.data(), block.size()));
    commands->dispatch((count + kThreads - 1) / kThreads);
    commands->endComputePass();
    if (liquid && count > 1 &&
        !_impl->settle(*device, *commands, *liquid,
                       _impl->pending[taken].rounds))
      return false;
    moved += cost;
  }
  if (own && !own->submit(false))
    return false;
  const StepUniform &last = _impl->pending[taken - 1].step;
  _impl->drawnSlot = last.range[1];
  _impl->drawnCount = last.range[2];
  _impl->sortedFor.reset();
  _impl->placedFor.reset();
  _impl->pointsFor.reset();
  _impl->linkedFor.reset();
  _impl->pending.erase(_impl->pending.begin(),
                       _impl->pending.begin() + std::ptrdiff_t(taken));
  return true;
}

bool PhParticleSystem::Impl::settle(PhGpuDevice &device,
                                    PhGpuCommandBuffer &commands,
                                    LiquidUniform u, int rounds) {
  PhGpuComputePipeline *const find = liquidPipeline(device, LiquidPass::Find);
  PhGpuComputePipeline *const press = liquidPipeline(device, LiquidPass::Press);
  PhGpuComputePipeline *const push = liquidPipeline(device, LiquidPass::Push);
  PhGpuComputePipeline *const end = liquidPipeline(device, LiquidPass::End);
  PhPointGrid::Source alive;
  alive.buffer = particles.get();
  alive.particles = true;
  alive.first = u.range[0];
  alive.slots = u.range[1];
  alive.count = u.range[2];
  if (!find || !press || !push || !end ||
      !ensureStorage(device, pushed[0], capacity * 16) ||
      !ensureStorage(device, pushed[1], capacity * 16) ||
      !ensureStorage(device, nearOnes,
                     (capacity + kThreads - 1) / kThreads * kThreads *
                         kNearBytes) ||
      !grid.build(commands, alive, u.liquid[0], capacity))
    return false;
  u.counts[0] = grid.placeMask();
  u.counts[1] = static_cast<uint32_t>(meets.size());
  u.round[0] = kLiquidPush;
  const auto run = [&](PhGpuComputePipeline &pipeline,
                       std::span<PhGpuBuffer *const> written,
                       std::span<PhGpuBuffer *const> read) {
    if (!commands.beginComputePass(written, true))
      return false;
    commands.bindComputePipeline(pipeline);
    commands.bindComputeStorageBuffers(0, read);
    commands.pushComputeUniformData(0, bytesOf(u));
    commands.dispatch((u.range[2] + kThreads - 1) / kThreads);
    commands.endComputePass();
    return true;
  };
  PhGpuBuffer *const from = pushed[0].get();
  PhGpuBuffer *const by = pushed[1].get();
  PhGpuBuffer *const found[] = {nearOnes.get(), from};
  PhGpuBuffer *const finding[] = {grid.points(), grid.places()};
  if (!run(*find, found, finding))
    return false;
  for (int round = 0; round < rounds; ++round) {
    PhGpuBuffer *const pressing[] = {from, nearOnes.get(), colliders.get(),
                                     fields.buffer()};
    PhGpuBuffer *const pushing[] = {by,
                                    nearOnes.get(),
                                    colliders.get(),
                                    fields.buffer(),
                                    grid.points(),
                                    particles.get(),
                                    table.get()};
    if (!run(*press, std::span(&by, 1), pressing) ||
        !run(*push, std::span(&from, 1), pushing))
      return false;
  }
  PhGpuBuffer *const written[] = {particles.get(), trails.get()};
  PhGpuBuffer *const read[] = {from, nearOnes.get(), grid.points()};
  return run(*end, written, read);
}

bool PhParticleSystem::isBehind() const { return !_impl->pending.empty(); }

bool PhParticleSystem::sort(PhGpuCommandBuffer &commands, const View &view) {
  if (_impl->drawnCount == 0 || !_impl->particles || !_impl->table)
    return true;
  KeysUniform u{};
  std::memcpy(u.model, view.model.data(), sizeof(u.model));
  PhSight(view.viewProjection).write(u.eye, view.cameraPosition);
  u.range[0] = _impl->drawnSlot;
  u.range[1] = _impl->capacity;
  u.range[2] = _impl->drawnCount;
  u.timing[0] = _impl->sinceDrawn();
  // Another view from the same place, as a panorama's six are.
  if (_impl->sortedFor == u)
    return true;
  _impl->sortedFor.reset();
  PhGpuDevice *device = gpuDevice();
  PhGpuComputePipeline *pipeline =
      device ? readingPipeline(*device, &PipelineCache::keys,
                               "exe://shader/particle_keys.comp.spv")
             : nullptr;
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
  if (!device)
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
  const PhSight sight(view.viewProjection);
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
  u.sheet[2] = textured ? 1.0f : 0.0f;
  const uint64_t done = _impl->planned - _impl->pending.size();
  const uint64_t every = _impl->trailSteps();
  u.trail[0] = s.trail;
  u.trail[1] = static_cast<float>(double(done % every) * _impl->stepSeconds) +
               _impl->sinceDrawn();
  u.trail[2] = static_cast<float>(double(every) * _impl->stepSeconds);
  u.trail[3] = std::max(s.trailWidth, 0.0f);
  u.band[0] = kTrailPoints;
  u.band[1] = static_cast<uint32_t>(done / every % kTrailPoints);
  u.band[2] = _impl->drawnCount;

  const float look[8] = {
      additive ? 1.0f : 0.0f,
      textured && phHoldsLinearLight(picture.texture->format()) ? 1.0f : 0.0f,
      picture.premultiplied ? 1.0f : 0.0f,
      phHoldsLinearLight(view.colorFormat) ? 0.0f : 1.0f,
      soft ? 1.0f / s.softness : 0.0f};

  const PhFogUniform fog = view.fog ? *view.fog : PhFogUniform();

  // `third`: what the form reads beside the particles and the table. False
  // when there is no pipeline to draw with.
  const auto bindAs = [&](Form form, bool pictured, PhGpuBuffer *third) {
    PhGpuPipeline *pipeline =
        drawPipeline(*device, {form, view.colorFormat, view.hasDepth,
                               view.sampleCount, additive, pictured, soft});
    if (!pipeline)
      return false;
    commands.bindGraphicsPipeline(*pipeline);
    commands.pushVertexUniformData(0, bytesOf(u));
    commands.pushVertexUniformData(1, bytesOf(fog));
    commands.pushFragmentUniformData(0, bytesOf(look));
    PhGpuBuffer *const buffers[] = {_impl->particles.get(), _impl->table.get(),
                                    third};
    commands.bindVertexStorageBuffers(0,
                                      std::span(buffers).first(third ? 3 : 2));
    if (pictured)
      commands.bindFragmentSampler(0, *picture.texture, *picture.sampler);
    if (soft)
      commands.bindFragmentSampler(pictured ? 1 : 0, *view.sceneDepth,
                                   *depthSampler);
    return true;
  };
  // The picture is of the particle, not of its trail.
  if (s.trail > 0.0f && _impl->ensureTrailQuads(*device) &&
      bindAs(Form::Trails, false, _impl->trails.get())) {
    commands.bindIndexBuffer(*_impl->trailQuads, 0, false);
    commands.drawIndexed(kTrailPoints * 6, _impl->drawnCount, 0, 0, 0);
  }
  if (!_impl->links.isEmpty()) {
    PhPointLinks::View lines;
    lines.colorFormat = view.colorFormat;
    lines.hasDepth = view.hasDepth;
    lines.sampleCount = view.sampleCount;
    lines.model = view.model;
    lines.viewProjection = view.viewProjection;
    lines.cameraPosition = view.cameraPosition;
    lines.viewportHeight = view.viewportHeight;
    lines.fog = view.fog;
    lines.sceneDepth = view.sceneDepth;
    lines.softness = s.softness;
    lines.width = s.linkWidth * modelScale;
    lines.tint = view.tint;
    lines.brightness = s.brightness;
    lines.additive = additive;
    _impl->links.draw(commands, lines);
  }
  if (view.bandsOnly)
    return;
  // Six vertices each rather than an instance each: many GPUs fill their
  // vertex batches from one instance at a time.
  if (s.facing == PhParticleFacing::Ribbon) {
    if (_impl->drawnCount > 1 && bindAs(Form::Ribbon, textured, nullptr))
      commands.draw((_impl->drawnCount - 1) * (kRibbonSteps + 2) * 6);
    return;
  }
  // Unsorted, the table stands in for the order, never read.
  if (bindAs(Form::Pictures, textured,
             _impl->sortedFor ? _impl->order.get() : _impl->table.get()))
    commands.draw(_impl->drawnCount * 6);
}

bool PhParticleSystem::place(const Placing &placing,
                             PhGpuCommandBuffer *given) {
  if (_impl->drawnCount == 0 || !_impl->particles || !_impl->table)
    return true;
  const PhParticleSettings &s = *_impl->settings;
  PlaceUniform u{};
  std::memcpy(u.model, placing.model.data(), sizeof(u.model));
  u.range[0] = _impl->drawnSlot;
  u.range[1] = _impl->capacity;
  u.range[2] = _impl->drawnCount;
  u.range[3] = _impl->seed;
  u.looks[0] = _impl->sinceDrawn();
  u.looks[1] = s.facing == PhParticleFacing::Stretched
                   ? std::max(s.stretch, 0.0f)
                   : -1.0f;
  u.looks[2] = std::max(s.brightness, 0.0f);
  u.looks[3] = placing.sizeScale;
  put(u.turning, PhVector2f(radians(s.rotation.x()), radians(s.rotation.y())),
      PhVector2f(radians(s.spin.x()), radians(s.spin.y())));
  put(u.tint, placing.tint);
  // Held still, they stay: a shadow of them need not be drawn again.
  if (_impl->placedFor == u)
    return true;
  _impl->placedFor.reset();
  PhGpuDevice *device = gpuDevice();
  PhGpuComputePipeline *pipeline =
      device ? readingPipeline(*device, &PipelineCache::place,
                               "exe://shader/particle_place.comp.spv")
             : nullptr;
  if (!pipeline ||
      !Impl::ensureStorage(*device, _impl->placed,
                           _impl->capacity * PhMeshPlacements::Stride))
    return false;
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  PhGpuBuffer *const written[] = {_impl->placed.get()};
  if (!commands || !commands->beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {_impl->particles.get(), _impl->table.get()};
  commands->bindComputePipeline(*pipeline);
  commands->bindComputeStorageBuffers(0, read);
  commands->pushComputeUniformData(0, bytesOf(u));
  commands->dispatch((_impl->drawnCount + kThreads - 1) / kThreads);
  commands->endComputePass();
  if (own && !own->submit(false))
    return false;
  _impl->placedFor = u;
  ++_impl->placedVersion;
  return true;
}

bool PhParticleSystem::Impl::writePoints(PhGpuDevice &device,
                                         PhGpuCommandBuffer &commands,
                                         const PointsUniform &u,
                                         uint32_t room) {
  if (pointsFor == u)
    return true;
  pointsFor.reset();
  PhGpuComputePipeline *pipeline = readingPipeline(
      device, &PipelineCache::points, "exe://shader/particle_points.comp.spv");
  const uint32_t bytes = room * PhGpuPoints::Stride;
  if (!pipeline || ((!points || points->size() < bytes) &&
                    !ensureStorage(device, points, bytes)))
    return false;
  PhGpuBuffer *const written[] = {points.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {particles.get(), table.get()};
  commands.bindComputePipeline(*pipeline);
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, bytesOf(u));
  commands.dispatch((u.range[2] + kThreads - 1) / kThreads);
  commands.endComputePass();
  pointsFor = u;
  return true;
}

PhParticleSystem::Points PhParticleSystem::points(PhGpuCommandBuffer *given) {
  if (_impl->drawnCount == 0 || !_impl->particles || !_impl->table)
    return {};
  const PointsUniform u = _impl->pointsUpTo(_impl->drawnCount);
  if (_impl->pointsFor != u) {
    PhGpuDevice *device = gpuDevice();
    std::unique_ptr<PhGpuCommandBuffer> own;
    if (device && !given)
      own = device->acquireCommandBuffer();
    PhGpuCommandBuffer *const commands = given ? given : own.get();
    if (!device || !commands ||
        !_impl->writePoints(*device, *commands, u, _impl->capacity))
      return {};
    if (own && !own->submit(false)) {
      _impl->pointsFor.reset();
      return {};
    }
  }
  return {_impl->points.get(), _impl->drawnCount};
}

bool PhParticleSystem::link(PhGpuCommandBuffer *given) {
  const PhParticleSettings &s = *_impl->settings;
  if (!(s.linkDistance > 0.0f) || s.linkMost < 1 || _impl->drawnCount < 2 ||
      !_impl->particles || !_impl->table) {
    _impl->links.clear();
    _impl->linkedFor.reset();
    return true;
  }
  const PointsUniform u =
      _impl->pointsUpTo(std::min(_impl->drawnCount, PhPointLinks::MostPoints));
  // Held still, they stay.
  if (_impl->linkedFor == u)
    return true;
  _impl->linkedFor.reset();
  _impl->links.clear();
  const uint32_t room = std::min(_impl->capacity, PhPointLinks::MostPoints);
  PhGpuDevice *device = gpuDevice();
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (device && !given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  if (!device || !commands || !_impl->writePoints(*device, *commands, u, room))
    return false;
  PhPointLinks::Finding finding;
  finding.points = _impl->points.get();
  finding.count = u.range[2];
  finding.distance = s.linkDistance;
  finding.most = s.linkMost;
  finding.opacity = s.linkOpacity;
  const bool found = _impl->links.find(*commands, finding, room);
  if ((own && !own->submit(false)) || !found) {
    _impl->links.clear();
    _impl->pointsFor.reset();
    return false;
  }
  _impl->linkedFor = u;
  return true;
}

std::vector<PhPointLinks::Line> PhParticleSystem::readLinks() const {
  return _impl->links.read();
}

PhMeshPlacements PhParticleSystem::placements() const {
  PhMeshPlacements placements;
  if (_impl->placedFor) {
    placements.buffer = _impl->placed.get();
    placements.count = _impl->drawnCount;
    placements.order = _impl->sortedFor ? _impl->order.get() : nullptr;
  }
  return placements;
}

uint64_t PhParticleSystem::placementsVersion() const {
  return _impl->placedVersion;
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
  _impl->trails.reset();
  _impl->trailQuads.reset();
  _impl->table.reset();
  _impl->colliders.reset();
  _impl->forces.reset();
  _impl->fields.release();
  _impl->order.reset();
  _impl->placed.reset();
  _impl->points.reset();
  _impl->grid.release();
  for (auto &places : _impl->pushed)
    places.reset();
  _impl->nearOnes.reset();
  _impl->links.release();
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
      .value("Stretched", PhParticleFacing::Stretched)
      .value("Ribbon", PhParticleFacing::Ribbon);

  PhEnum<PhParticleCollision>("ParticleCollision")
      .module("Render")
      .value("None", PhParticleCollision::None)
      .value("Bounce", PhParticleCollision::Bounce)
      .value("Die", PhParticleCollision::Die);

  PhEnum<PhParticleBlend>("ParticleBlend")
      .module("Render")
      .value("Additive", PhParticleBlend::Additive)
      .value("Alpha", PhParticleBlend::Alpha);
}
