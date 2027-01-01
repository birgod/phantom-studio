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
#include "render/PhLighting3d.hpp"
#include "render/PhMatterSolver.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhParticleEntries.hpp"
#include "render/PhParticleEvents.hpp"
#include "render/PhParticleFloat.hpp"
#include "render/PhPointGrid.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhSight.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <bit>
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
#include <tuple>
#include <utility>

namespace {

constexpr uint32_t kTableEntries = 64;
constexpr uint32_t kTableFloats = 8;
constexpr uint32_t kThreads = 64;
// Kept of the way each particle came: enough to bend smoothly, and each costs
// two vertices of every particle's.
constexpr uint32_t kTrailPoints = PhParticleSystem::TrailPoints;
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
// And in each part of a step one of sand, snow, mud or jelly.
constexpr uint64_t kMatterCost = 3;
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
  float body[4];
};
static_assert(sizeof(DrawUniform) == 320);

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
  bool marks;
  bool lit; // not of the masks
  // Of a light: the first of its passes, and the second.
  enum class Shadow { None, Ends, Sums } shadow;
  auto operator<=>(const DrawKey &) const = default;
};

// What the fragment shaders of those are called after.
constexpr const char *kShadowPasses[] = {"", "_ends", "_shadow"};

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
  std::array<std::unique_ptr<PhGpuComputePipeline>, 5> liquid;
  // By the form, whether it is textured, soft, for marks, lit, and for shadows.
  std::map<std::tuple<Form, bool, bool, bool, bool, DrawKey::Shadow>,
           std::unique_ptr<PhGpuShader>>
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
    dropped.shaders.clear();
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
  // The particles, their trails, what became of them.
  desc.readWriteStorageBuffers = 3;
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
enum class LiquidPass { Find, Press, Push, End, Stir };

PhGpuComputePipeline *liquidPipeline(PhGpuDevice &device, LiquidPass pass) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.liquid[static_cast<size_t>(pass)];
  if (slot)
    return slot.get();
  dropAtTeardown(cache);
  constexpr const char *kPasses[] = {"_find", "", "_push", "_end", "_stir"};
  PhGpuComputePipeline::Desc desc;
  desc.path = std::string("exe://shader/particle_liquid") +
              kPasses[static_cast<size_t>(pass)] + ".comp.spv";
  constexpr uint32_t kRead[] = {2, 4, 7, 3, 4};
  constexpr uint32_t kWritten[] = {2, 1, 1, 2, 1};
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
  auto &shader = cache.shaders[{key.form, key.textured, key.soft, key.marks,
                                key.lit, key.shadow}];
  if (!shader) {
    auto made = device.newShader();
    if (!made->loadVertexBytecodeFromFile(
            std::string("exe://shader/") +
            kForms[static_cast<size_t>(key.form)] + (key.marks ? "_mark" : "") +
            (key.lit ? "_lit" : "") +
            (key.shadow != DrawKey::Shadow::None ? "_shadow" : "") +
            ".vert.spv") ||
        !made->loadFragmentBytecodeFromFile(
            std::string("exe://shader/particle") +
            (key.textured ? "_textured" : "") + (key.soft ? "_soft" : "") +
            (key.marks ? "_mark" : "") + (key.lit ? "_lit" : "") +
            kShadowPasses[static_cast<size_t>(key.shadow)] + ".frag.spv"))
      return nullptr;
    made->setVertexUniformBufferCount(key.lit ? 3 : 2);
    made->setVertexStorageBufferCount(key.lit                    ? 4
                                      : key.form == Form::Ribbon ? 2
                                                                 : 3);
    made->setVertexSamplerCount(key.lit ? 3 : 0);
    made->setFragmentUniformBufferCount(1);
    made->setFragmentSamplerCount(
        (key.textured ? 1 : 0) + (key.soft ? 1 : 0) +
        (key.shadow == DrawKey::Shadow::Sums ? 1 : 0));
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
  if (key.shadow != DrawKey::Shadow::None) {
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  }
  if (key.shadow == DrawKey::Shadow::Ends)
    desc.colorBlendOp = desc.alphaBlendOp = PhGpuBlendOp::Max;
  if (key.marks) {
    desc.depthWriteEnable = true;
    phLeaveMark(desc);
  }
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
  // Of a follower, or one born of water, the last step there was something for
  // it to be born of, and that its slots still hold those of another time.
  std::optional<uint64_t> lastFed;
  uint32_t fedFrom = 0; // how many slots what it is born of has, 0 for none
  bool stale = false;
  bool fresh = false; // begun, and not gone anywhere yet
  // moveTo()'s, until prepare() is over.
  std::vector<Follower> followers;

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
    std::optional<PhMatterSolver::Step> matter;
    bool isFed = false; // by water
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
  uint64_t pointsVersion = 0;
  std::optional<PointsUniform> linkedFor;

  // ── The GPU's ─────────────────────────────────────────────────────────────
  std::unique_ptr<PhGpuBuffer> particles;
  std::unique_ptr<PhGpuBuffer> trails;
  std::unique_ptr<PhGpuBuffer> notes;      // particle_notes.hlsli, by the slot
  std::unique_ptr<PhGpuBuffer> stirred;    // how fast each is, by the slot
  bool isStirred = false;                  // that is of the last step
  PhParticleEvents events;                 // what bears a follower's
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
  PhMatterSolver solver;                 // of sand, snow, mud and jelly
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
  // Of a follower, `leader` is what it is born of.
  void begin(uint64_t step, double seconds, const Emitter &emitter,
             const Impl *leader = nullptr) {
    fedFrom = leader ? leader->capacity : emitter.places;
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
    lastFed.reset();
    stale = fresh = true;
    lastColliders.clear();
    lastForces.clear();
    lastTime = seconds;
    lastMatrix = emitter.matrix;
    lastSource = emitter.sourceMatrix;
    seed = emitter.seed;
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
      if (planned.matter)
        planned.matter->from = planned.matter->pace = 0.0f;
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

  // Of a follower, `leader` has planned as many already.
  void planStep(const Emitter &emitter, const Place &from, const Place &to,
                const Impl *leader) {
    const PhParticleSettings &s = *settings;
    const uint64_t step = planned++;
    const uint64_t period = durationSteps(emitter);
    const bool isOn = emitter.loop || step < period;
    const bool bearsNone = leader || emitter.places > 0;
    if (leader ? leader->pending[pending.size()].step.range[2] > 0 : isOn)
      lastFed = step;
    const bool emitting = !bearsNone && isOn;
    emission.setRate(step, emitting ? rateFor(emitter) : 0.0);

    const bool beginning = emitter.loop ? step % period == 0 : step == 0;
    const uint64_t burst = beginning && !bearsNone
                               ? static_cast<uint64_t>(std::max(s.burst, 0))
                               : 0;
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
    if (bearsNone) {
      // Any slot may hold one: the GPU alone knows. As long as one can live on.
      const bool any = lastFed && step - *lastFed <= lifeSteps();
      u.range[0] = u.range[1] = 0;
      u.range[2] = u.born[0] = any ? capacity : 0;
      u.trail[3] = 1;
    }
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
    planned.isFed = emitter.places > 0 && isOn;
    if (s.isSolid()) {
      PhMatterSolver::Step &m = planned.matter.emplace(
          PhMatterSolver::stepOf(s, stepSeconds, emitter.unit,
                                 to.emitter.toEigen().block<3, 1>(0, 3)));
      m.uniform.range[0] = u.range[1];
      m.uniform.range[1] = u.range[3];
      m.uniform.range[2] = u.range[2];
      m.uniform.range[3] = emitter.seed;
      m.uniform.sizes[3] = u.met[1];
      m.uniform.meeting[2] = u.meeting[2];
      m.uniform.meeting[3] = u.rebound[1];
      std::copy_n(u.trail, 4, m.uniform.trail);
      m.from = u.meeting[0];
      m.pace = u.meeting[1];
    }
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
    l.meeting[3] = std::max(emitter.unit, 1e-6f);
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
  double stepFor(const std::vector<Follower> &following) const;
  static void keepStep(PhParticleSystem &system, double step,
                       const std::vector<Follower> &following);
  uint64_t windowSteps(const std::vector<Follower> &following) const;
  void beginFollowers(uint64_t step, double seconds,
                      const std::vector<Follower> &all) const;
  void lead(double seconds, uint64_t target,
            const std::vector<Follower> &following);
  void advance(double seconds, uint64_t target, const Emitter &emitter,
               const Impl *leader);

  struct Bound {
    PhGpuTexture *texture;
    PhGpuSampler *sampler;
  };
  // What the steps of one frame have in common.
  struct Run {
    Impl *impl = nullptr;
    const Follower *as = nullptr; // none for the first
    Source source;
    bool ready = false;
    bool linear = false;
    // The cache's, or the graph's own.
    PhGpuComputePipeline *pipeline = nullptr;
    std::shared_ptr<PhGpuComputePipeline> graphed;
    // The step's block, and what the graph is given after it.
    std::vector<uint8_t> block;
    std::vector<Bound> textures;
    std::vector<PhGpuBuffer *> read;
    size_t grid = 0; // where in those its two are
    std::vector<Run> followers;
  };
  bool start(PhGpuDevice &device, PhGpuCommandBuffer &commands, Run &run,
             const std::vector<Follower> &following);
  static uint64_t costOf(const Run &run, size_t which);
  // The `which`th of the steps left, and those of the followers after it. Of a
  // follower, `leader` has gone that one already.
  bool go(PhGpuDevice &device, PhGpuCommandBuffer &commands, Run &run,
          size_t which, const Impl *leader);
  bool stepOn(PhGpuDevice &device, PhGpuCommandBuffer &commands, Run &run,
              size_t which);
  bool bearFrom(PhGpuCommandBuffer &commands, const Run &run, size_t which,
                const Impl &leader);
  bool bearOf(PhGpuCommandBuffer &commands, const Run &run, size_t which,
              const Source::Water &water);
  PhParticleEvents::New newOnes(const Run &run) const;
  PhParticleEvents::Birth birthIn(size_t which) const;
  // What came of a liquid's splashing goes on by where in it each is, or of
  // water's by where on it.
  bool floatOn(PhGpuCommandBuffer &commands, size_t which, const Impl &leader);
  bool floatOn(PhGpuCommandBuffer &commands, size_t which,
               const Source::Water &water);
  PhParticleFloat::Floating floatingIn(size_t which) const;
  static void finish(Run &run, size_t taken);
  // Has the GPU hold what an edit changed, without a step to show it.
  static bool freshen(PhGpuDevice &device, Impl &impl,
                      const std::vector<Follower> &following);

  // Has those of a liquid keep out of one another's way, after a step.
  // `stirs`: how fast each is whipped up is asked for.
  bool settle(PhGpuDevice &device, PhGpuCommandBuffer &commands,
              LiquidUniform u, int rounds, bool stirs);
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
      auto texture = given.texture(program->textures[slot]);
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
  if (settings->trail != _impl->settings->trail ||
      settings->matter != _impl->settings->matter)
    clear();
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

// The shortest that any of them needs, for all go in step.
double
PhParticleSystem::Impl::stepFor(const std::vector<Follower> &following) const {
  double step = stepOf(*settings);
  for (const Follower &each : following)
    step = std::min(step, each.system->_impl->stepFor(each.followers));
  return step;
}

void PhParticleSystem::Impl::keepStep(PhParticleSystem &system, double step,
                                      const std::vector<Follower> &following) {
  if (system._impl->stepSeconds != step)
    system.clear();
  system._impl->stepSeconds = step;
  for (const Follower &each : following)
    keepStep(*each.system, step, each.followers);
}

// How far back something that can be seen of them may have begun.
uint64_t PhParticleSystem::Impl::windowSteps(
    const std::vector<Follower> &following) const {
  uint64_t longest = 0;
  for (const Follower &each : following)
    longest =
        std::max(longest, each.system->_impl->windowSteps(each.followers));
  return lifeSteps() + longest;
}

void PhParticleSystem::Impl::beginFollowers(
    uint64_t step, double seconds, const std::vector<Follower> &all) const {
  for (const Follower &each : all) {
    each.system->_impl->begin(step, seconds, each.emitter, this);
    each.system->_impl->beginFollowers(step, seconds, each.followers);
  }
}

void PhParticleSystem::moveTo(double seconds, const Emitter &emitter,
                              std::vector<Follower> followers) {
  seconds = std::max(0.0, seconds);
  Impl::keepStep(*this, _impl->stepFor(followers), followers);
  const auto target = static_cast<uint64_t>(
      std::floor(seconds / _impl->stepSeconds + kSameMoment));
  const uint64_t window = _impl->windowSteps(followers);
  if (!_impl->begun || _impl->fedFrom != emitter.places ||
      emitter.seed != _impl->seed || target < _impl->planned ||
      target - _impl->planned > window) {
    const uint64_t first = target > window ? target - window : 0;
    clear();
    _impl->begin(first, seconds, emitter);
    _impl->beginFollowers(first, seconds, followers);
  }
  _impl->advance(seconds, target, emitter, nullptr);
  _impl->lead(seconds, target, followers);
  _impl->followers = std::move(followers);
}

// They have the same steps left as this one, for each to come after its own.
void PhParticleSystem::Impl::lead(double seconds, uint64_t target,
                                  const std::vector<Follower> &following) {
  const uint64_t done = planned - pending.size();
  for (const Follower &each : following) {
    Impl &impl = *each.system->_impl;
    if (impl.fedFrom != capacity || impl.seed != each.emitter.seed ||
        impl.planned - impl.pending.size() != done)
      each.system->clear();
    if (!impl.begun)
      impl.begin(done, seconds, each.emitter, this);
    impl.advance(seconds, target, each.emitter, this);
    impl.lead(seconds, target, each.followers);
  }
}

void PhParticleSystem::Impl::advance(double seconds, uint64_t target,
                                     const Emitter &emitter,
                                     const Impl *leader) {
  phHoldFields(fields, shownColliders(emitter), shownForces(emitter));
  setColliders(emitter);
  setForces(emitter);
  const double met = double(planned) * stepSeconds;
  const auto partAt = [&](uint64_t step) {
    return seconds > met
               ? static_cast<float>(std::clamp(
                     (double(step) * stepSeconds - met) / (seconds - met), 0.0,
                     1.0))
               : 1.0f;
  };

  // Where the emitter was in between is on the way from where it was.
  const double since = seconds - lastTime;
  const auto placeAt = [&](uint64_t step) {
    const double part =
        since > 0.0 ? (double(step) * stepSeconds - lastTime) / since : 1.0;
    const auto t = static_cast<float>(std::clamp(part, 0.0, 1.0));
    const auto between = [t](const PhMatrix4f &from, const PhMatrix4f &to) {
      return PhMatrix4f((1.0f - t) * from.toEigen() + t * to.toEigen());
    };
    return Place{between(lastMatrix, emitter.matrix),
                 between(lastSource, emitter.sourceMatrix), partAt(step)};
  };
  // Where they all are as it begins is where they come from, too.
  if (fresh || planned < target) {
    const float part = partAt(target);
    while (planned < target)
      planStep(emitter, placeAt(planned), placeAt(planned + 1), leader);
    leave(lastColliders, shownColliders(emitter), part);
    leave(lastForces, shownForces(emitter), part);
  }
  fresh = false;
  lastTime = seconds;
  lastMatrix = emitter.matrix;
  lastSource = emitter.sourceMatrix;
  sinceStep = static_cast<float>(
      std::clamp(seconds - double(target) * stepSeconds, 0.0, stepSeconds));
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
  case Kind::Water:
    return water.places && water.stirred && water.count > 0;
  }
  return false;
}

bool PhParticleSystem::Impl::freshen(PhGpuDevice &device, Impl &impl,
                                     const std::vector<Follower> &following) {
  if (impl.tableStale && impl.particles && !impl.ensureGpu(device))
    return false;
  return std::ranges::all_of(following, [&](const Follower &each) {
    return freshen(device, *each.system->_impl, each.followers);
  });
}

bool PhParticleSystem::Impl::start(PhGpuDevice &device,
                                   PhGpuCommandBuffer &commands, Run &run,
                                   const std::vector<Follower> &following) {
  using Kind = Source::Kind;
  // Bound whether or not anything is written down.
  if (!ensureGpu(device) ||
      !ensureStorage(device, notes, following.empty() ? 16 : capacity * 4))
    return false;
  const Source &source = run.source;
  // None of a follower's are born in its own step, nor of water's.
  run.ready = !run.as && source.kind != Kind::Water && source.isReady();
  const Kind kind = run.ready ? source.kind : Kind::None;
  const PhShaderGraphProgram *const program = graph.program.get();
  if (program)
    run.graphed = stepPipeline(device, kind, *program);
  run.pipeline = program ? run.graphed.get() : stepPipeline(device, kind);
  if (!run.pipeline)
    return false;
  run.block.resize(sizeof(StepUniform));
  run.textures = bindGraph(run.block);
  run.read = {table.get()};
  if (kind == Kind::Mesh)
    run.read.insert(run.read.end(), {source.vertices, source.triangles});
  else if (kind == Kind::Points)
    run.read.push_back(source.points);
  run.read.insert(run.read.end(), {colliders.get(), forces.get()});
  // The grid's two, made anew for each step. Without one the table stands in.
  run.grid = run.read.size();
  run.read.insert(run.read.end(), 2, table.get());
  run.read.push_back(fields.buffer());
  run.linear =
      kind == Kind::Texture && phHoldsLinearLight(source.texture->format());
  if (!fields.write(commands))
    return false;
  for (const Follower &each : following) {
    Run follows;
    follows.impl = each.system->_impl.get();
    follows.as = &each;
    if (!follows.impl->start(device, commands, follows, each.followers))
      return false;
    run.followers.push_back(std::move(follows));
  }
  return true;
}

uint64_t PhParticleSystem::Impl::costOf(const Run &run, size_t which) {
  const auto &[step, liquid, rounds, matter, isFed] = run.impl->pending[which];
  const uint64_t count = step.range[2];
  const bool flocking =
      step.pulled[1] != 0 && std::min(step.born[0], step.range[2]) > 1;
  uint64_t cost =
      count * (1 + (flocking ? kFlockingCost : 0) + (liquid ? kLiquidCost : 0) +
               (matter ? kMatterCost * uint64_t(matter->parts) : 0));
  for (const Run &each : run.followers) {
    cost += costOf(each, which);
    // To look at what is round each takes as long as in a flock.
    if (each.as->event == PhParticleEvent::Splash)
      cost += each.impl->pending[which].step.range[2] * uint64_t(kFlockingCost);
  }
  return cost;
}

bool PhParticleSystem::prepare(const Source &source,
                               PhGpuCommandBuffer *given) {
  PhGpuDevice *device = gpuDevice();
  // The followers need not be there any longer than this.
  const std::vector<Follower> followers = std::move(_impl->followers);
  _impl->followers.clear();
  if (_impl->pending.empty())
    return device ? Impl::freshen(*device, *_impl, followers)
                  : !_impl->tableStale || !_impl->particles;
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (device && !given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  Impl::Run run;
  run.impl = _impl.get();
  run.source = source;
  if (!device || !commands || !_impl->start(*device, *commands, run, followers))
    return false;
  uint64_t moved = 0;
  size_t taken = 0;
  // Of shorter steps as many more: what a frame shows is as long.
  const auto parts =
      static_cast<size_t>(std::lround(Step / _impl->stepSeconds));
  for (; taken < _impl->pending.size() && taken < kMostSteps * parts; ++taken) {
    const uint64_t cost = Impl::costOf(run, taken);
    if (taken >= kLeastSteps * parts && moved + cost > kParticlesPerFrame)
      break;
    if (!_impl->go(*device, *commands, run, taken, nullptr))
      return false;
    moved += cost;
  }
  if (own && !own->submit(false))
    return false;
  Impl::finish(run, taken);
  return true;
}

void PhParticleSystem::Impl::finish(Run &run, size_t taken) {
  Impl &impl = *run.impl;
  const StepUniform &last = impl.pending[taken - 1].step;
  impl.drawnSlot = last.range[1];
  impl.drawnCount = last.range[2];
  impl.sortedFor.reset();
  impl.placedFor.reset();
  impl.pointsFor.reset();
  impl.linkedFor.reset();
  impl.pending.erase(impl.pending.begin(),
                     impl.pending.begin() + std::ptrdiff_t(taken));
  for (Run &each : run.followers)
    finish(each, taken);
}

bool PhParticleSystem::Impl::go(PhGpuDevice &device,
                                PhGpuCommandBuffer &commands, Run &run,
                                size_t which, const Impl *leader) {
  isStirred = false;
  const bool onWater =
      !leader && run.source.kind == Source::Kind::Water && run.source.isReady();
  if (pending[which].step.range[2] > 0) {
    if (fedFrom > 0 && stale) {
      const PhParticleEvents::New slots{.particles = particles.get(),
                                        .slots = capacity};
      if (!events.clear(commands, leader ? leader->capacity : fedFrom, slots))
        return false;
      stale = false;
    }
    if (!stepOn(device, commands, run, which))
      return false;
    const bool splashes = leader && run.as->event == PhParticleEvent::Splash;
    if (splashes && leader->isStirred && !floatOn(commands, which, *leader))
      return false;
    // Those born of the leader's step set off with the next. Of one a liquid
    // had nothing to do in, nothing comes.
    if (leader && (!splashes || leader->isStirred) &&
        !bearFrom(commands, run, which, *leader))
      return false;
    if (onWater && (!floatOn(commands, which, run.source.water) ||
                    (pending[which].isFed &&
                     !bearOf(commands, run, which, run.source.water))))
      return false;
  }
  return std::ranges::all_of(run.followers, [&](Run &each) {
    return each.impl->go(device, commands, each, which, this);
  });
}

PhParticleEvents::New PhParticleSystem::Impl::newOnes(const Run &run) const {
  PhParticleEvents::New born;
  born.particles = particles.get();
  born.trails = trails.get();
  born.notes = notes.get();
  born.slots = capacity;
  born.trailPoints = trailPoints();
  born.noted = !run.followers.empty();
  return born;
}

PhParticleEvents::Birth PhParticleSystem::Impl::birthIn(size_t which) const {
  const StepUniform &step = pending[which].step;
  PhParticleEvents::Birth birth;
  std::memcpy(birth.fromOthers.data(), step.sourceTo, sizeof(step.sourceTo));
  std::memcpy(birth.emitter.data(), step.emitterTo, sizeof(step.emitterTo));
  birth.seed = step.born[3];
  birth.step = static_cast<float>(stepSeconds);
  return birth;
}

bool PhParticleSystem::Impl::bearOf(PhGpuCommandBuffer &commands,
                                    const Run &run, size_t which,
                                    const Source::Water &water) {
  PhParticleEvents::Others places;
  places.particles = water.places;
  places.notes = water.stirred;
  places.slots = places.count = water.count;
  PhParticleEvents::Birth birth = birthIn(which);
  // The places are the same for all the steps of a picture.
  birth.seed ^=
      std::bit_cast<uint32_t>(pending[which].step.timing[3]) * 2654435761u;
  birth.event = PhParticleEvent::Splash;
  birth.colored = false;
  const float each =
      water.size.x() * water.size.y() / static_cast<float>(water.count);
  birth.count = settings->rate * water.rateScale * each;
  birth.inherit = water.inherit;
  birth.speedScale = water.speedScale;
  birth.splashFrom = water.splashFrom;
  birth.splashReach = 0.5f * std::sqrt(each);
  return events.bear(commands, places, newOnes(run), *settings, birth);
}

bool PhParticleSystem::Impl::bearFrom(PhGpuCommandBuffer &commands,
                                      const Run &run, size_t which,
                                      const Impl &leader) {
  const StepUniform &theirs = leader.pending[which].step;
  PhParticleEvents::Others others;
  others.particles = leader.particles.get();
  const bool splashes = run.as->event == PhParticleEvent::Splash;
  others.notes = splashes ? leader.stirred.get() : leader.notes.get();
  others.first = theirs.range[1];
  others.slots = theirs.range[3];
  others.count = theirs.range[2];
  PhParticleEvents::Birth birth = birthIn(which);
  birth.event = run.as->event;
  birth.colored = run.as->colored;
  birth.count = (birth.event == PhParticleEvent::Alive || splashes
                     ? settings->rate
                     : static_cast<float>(settings->burst)) *
                run.as->emitter.rateScale;
  birth.inherit = run.as->inherit;
  birth.speedScale = run.as->emitter.speedScale;
  birth.splashFrom = run.as->splashFrom;
  birth.splashReach = leader.settings->liquidSpacing;
  return events.bear(commands, others, newOnes(run), *settings, birth);
}

PhParticleFloat::Floating
PhParticleSystem::Impl::floatingIn(size_t which) const {
  const StepUniform &step = pending[which].step;
  PhParticleFloat::Floating floating;
  floating.particles = particles.get();
  floating.first = step.range[1];
  floating.slots = step.range[3];
  floating.count = step.range[2];
  floating.gravity = settings->gravity;
  floating.step = static_cast<float>(stepSeconds);
  std::memcpy(floating.toWater.data(), step.sourceTo, sizeof(step.sourceTo));
  floating.toWater = floating.toWater.inverse();
  return floating;
}

bool PhParticleSystem::Impl::floatOn(PhGpuCommandBuffer &commands, size_t which,
                                     const Source::Water &water) {
  return PhParticleFloat::on(
      commands, floatingIn(which),
      PhParticleFloat::Surface{water.waves, water.ripples, water.size});
}

bool PhParticleSystem::Impl::floatOn(PhGpuCommandBuffer &commands, size_t which,
                                     const Impl &leader) {
  const StepUniform &theirs = leader.pending[which].step;
  PhParticleFloat::Liquid liquid;
  liquid.gridPoints = leader.grid.points();
  liquid.gridPlaces = leader.grid.places();
  liquid.placeMask = leader.grid.placeMask();
  liquid.particles = leader.particles.get();
  liquid.first = theirs.range[1];
  liquid.slots = theirs.range[3];
  liquid.reach = 2.0f * leader.settings->liquidSpacing;
  return PhParticleFloat::on(commands, floatingIn(which), liquid);
}

bool PhParticleSystem::Impl::stepOn(PhGpuDevice &device,
                                    PhGpuCommandBuffer &commands, Run &run,
                                    size_t which) {
  StepUniform &step = pending[which].step;
  const auto &liquid = pending[which].liquid;
  auto &matter = pending[which].matter;
  const uint32_t count = step.range[2];
  // Those that were there before it.
  const uint32_t old = std::min(step.born[0], count);
  const bool flocking = step.pulled[1] != 0 && old > 1;
  step.source[0] = run.source.count;
  step.source[1] = run.ready ? 0 : 1;
  step.source[2] = run.source.byBrightness ? 1 : 0;
  step.source[3] = run.source.colored ? 1 : 0;
  step.sourcePicture[2] =
      run.source.kind == Source::Kind::Mesh
          ? run.source.vertexLayout == PhMeshVertexLayout::Packed
          : run.source.layout == PhPointLayout::Full;
  step.sourcePicture[0] = run.linear ? 1 : 0;
  step.sourcePicture[1] = run.source.premultiplied ? 1 : 0;
  step.sourcePicture[3] =
      matter ? std::bit_cast<uint32_t>(settings->liquidSpacing) : 0;
  step.trail[2] = run.followers.empty() ? 0 : 1;
  step.met[0] = static_cast<uint32_t>(meets.size());
  step.pulled[0] = static_cast<uint32_t>(pulls.size());
  step.pulled[1] = flocking ? 1 : 0;
  if (flocking) {
    PhPointGrid::Source alive;
    alive.buffer = particles.get();
    alive.particles = true;
    alive.first = step.range[1];
    alive.slots = step.range[3];
    alive.count = old;
    if (!grid.build(commands, alive, step.flocking[0], capacity))
      return false;
    run.read[run.grid] = grid.points();
    run.read[run.grid + 1] = grid.places();
    step.pulled[2] = grid.placeMask();
  }
  // A pass each: a step goes on from the last one's result.
  PhGpuBuffer *const written[] = {particles.get(), trails.get(), notes.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline(*run.pipeline);
  commands.bindComputeStorageBuffers(0, run.read);
  uint32_t slot = 0;
  for (const auto &[texture, sampler] : run.textures)
    commands.bindComputeSampler(slot++, *texture, *sampler);
  if (run.ready && run.source.kind == Source::Kind::Texture)
    commands.bindComputeSampler(slot, *run.source.texture, *run.source.sampler);
  std::memcpy(run.block.data(), &step, sizeof(step));
  commands.pushComputeUniformData(
      0, PhByteArray(run.block.data(), run.block.size()));
  commands.dispatch((count + kThreads - 1) / kThreads);
  commands.endComputePass();
  if (matter) {
    matter->uniform.trail[2] = step.trail[2];
    matter->uniform.sizes[2] = static_cast<uint32_t>(meets.size());
    PhPointGrid::Source alive;
    alive.buffer = particles.get();
    alive.particles = true;
    alive.first = step.range[1];
    alive.slots = step.range[3];
    alive.count = count;
    if (!grid.build(commands, alive, PhMatterSolver::nodeOf(*matter), capacity))
      return false;
    return solver.run(device, commands, *matter,
                      {.particles = particles.get(),
                       .trails = trails.get(),
                       .notes = notes.get(),
                       .colliders = colliders.get(),
                       .fields = fields.buffer(),
                       .overLife = table.get(),
                       .order = grid.points()});
  }
  return !liquid || count < 2 ||
         settle(device, commands, *liquid, pending[which].rounds,
                std::ranges::any_of(
                    run.followers,
                    [](const Run &each) {
                      return each.as->event == PhParticleEvent::Splash;
                    }));
}

bool PhParticleSystem::Impl::settle(PhGpuDevice &device,
                                    PhGpuCommandBuffer &commands,
                                    LiquidUniform u, int rounds, bool stirs) {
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
  if (!run(*end, written, read))
    return false;
  if (!stirs)
    return true;
  PhGpuComputePipeline *const stir = liquidPipeline(device, LiquidPass::Stir);
  if (!stir || !ensureStorage(device, stirred, capacity * 4))
    return false;
  PhGpuBuffer *const to[] = {stirred.get()};
  PhGpuBuffer *const of[] = {from, nearOnes.get(), grid.points(),
                             particles.get()};
  isStirred = run(*stir, to, of);
  return isStirred;
}

bool PhParticleSystem::hasBegun() const { return _impl->begun; }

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
  if (view.forShadow && additive)
    return;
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
  u.sheet[3] = s.lighting;
  u.body[0] = s.roundness;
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

  // The masks go by the light of the view.
  const PhMark mark = view.mark.value_or(PhMark());
  const float look[8] = {
      additive ? 1.0f : 0.0f,
      textured && phHoldsLinearLight(picture.texture->format()) ? 1.0f : 0.0f,
      picture.premultiplied ? 1.0f : 0.0f,
      view.mark || phHoldsLinearLight(view.colorFormat) ? 0.0f : 1.0f,
      soft ? 1.0f / s.softness : 0.0f,
      static_cast<float>(mark.picture),
      static_cast<float>(mark.thing)};

  const PhFogUniform fog = view.fog ? *view.fog : PhFogUniform();

  // The masks go by what they cover, lit or not.
  const PhFrameLighting *const lighting =
      s.lighting > 0.0f && !view.mark && !view.forShadow ? view.lighting
                                                         : nullptr;
  const auto white = PhSurfaceMaterial3dResource::whiteTexture();
  const bool lit = lighting && lighting->lightBuffer && white &&
                   white->gpuTexture() && white->gpuSampler();
  PhLightUniformBlock lights{};
  const PhEnvironmentRenderData *around = nullptr;
  if (lit) {
    phPackLighting(lighting, lights);
    around = lighting->environment;
    // Not one that is still being worked out.
    if (!around || !around->irradiance || !around->mapSampler) {
      around = nullptr;
      lights.environment[3] = 0.0f;
    }
  }

  PhGpuSampler *const endsSampler =
      view.forShadow && view.shadowEnds ? PhSceneDepth::sampler() : nullptr;
  const auto shadow = !view.forShadow ? DrawKey::Shadow::None
                      : endsSampler   ? DrawKey::Shadow::Sums
                                      : DrawKey::Shadow::Ends;
  if (view.shadowEnds && !endsSampler)
    return;

  // `third`: what the form reads beside the particles and the table. False
  // when there is no pipeline to draw with.
  const auto bindAs = [&](Form form, bool pictured, PhGpuBuffer *third) {
    PhGpuPipeline *pipeline =
        drawPipeline(*device, {form, view.colorFormat, view.hasDepth,
                               view.sampleCount, additive, pictured, soft,
                               view.mark.has_value(), lit, shadow});
    if (!pipeline)
      return false;
    commands.bindGraphicsPipeline(*pipeline);
    commands.pushVertexUniformData(0, bytesOf(u));
    commands.pushVertexUniformData(1, bytesOf(fog));
    commands.pushFragmentUniformData(0, bytesOf(look));
    // The lights are the fourth: something stands in for a third never read.
    PhGpuBuffer *const buffers[] = {_impl->particles.get(), _impl->table.get(),
                                    third ? third : _impl->table.get(),
                                    lit ? lighting->lightBuffer : nullptr};
    commands.bindVertexStorageBuffers(0, std::span(buffers).first(lit     ? 4
                                                                  : third ? 3
                                                                          : 2));
    if (lit) {
      const auto bind = [&](uint32_t slot, PhGpuTexture *texture,
                            PhGpuSampler *sampler) {
        const bool there = texture && sampler;
        commands.bindVertexSampler(slot,
                                   there ? *texture : *white->gpuTexture(),
                                   there ? *sampler : *white->gpuSampler());
      };
      bind(0, around ? around->irradiance : nullptr,
           around ? around->mapSampler : nullptr);
      bind(1, lighting->shadowAtlas, lighting->shadowSampler);
      bind(2, lighting->cookieAtlas, lighting->cookieSampler);
      commands.pushVertexUniformData(2, bytesOf(lights));
    }
    if (pictured)
      commands.bindFragmentSampler(0, *picture.texture, *picture.sampler);
    if (soft)
      commands.bindFragmentSampler(pictured ? 1 : 0, *view.sceneDepth,
                                   *depthSampler);
    if (endsSampler)
      commands.bindFragmentSampler(pictured ? 1 : 0, *view.shadowEnds,
                                   *endsSampler);
    return true;
  };
  // The picture is of the particle, not of its trail.
  if (s.trail > 0.0f && _impl->ensureTrailQuads(*device) &&
      bindAs(Form::Trails, false, _impl->trails.get())) {
    commands.bindIndexBuffer(*_impl->trailQuads, 0, false);
    commands.drawIndexed(kTrailPoints * 6, _impl->drawnCount, 0, 0, 0);
  }
  if (!_impl->links.isEmpty() && !view.forShadow) {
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
    lines.mark = view.mark;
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
  ++pointsVersion;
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

PhParticleSystem::Slots PhParticleSystem::slots() const {
  return {_impl->drawnSlot, _impl->capacity};
}

uint64_t PhParticleSystem::placementsVersion() const {
  return _impl->placedVersion;
}

uint64_t PhParticleSystem::pointsVersion() const {
  return _impl->pointsVersion;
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

PhParticleSystem::State PhParticleSystem::takeState() const {
  const Impl &d = *_impl;
  State state;
  state.capacity = d.capacity;
  state.first = d.drawnSlot;
  state.count = d.drawnCount;
  state.seed = d.seed;
  state.steps = d.planned - d.pending.size();
  state.stepSeconds = d.stepSeconds;
  state.since = d.sinceDrawn();
  std::vector<uint8_t> bytes;
  if (d.drawnCount == 0 || !d.particles || !d.particles->read(bytes)) {
    state.count = 0;
    return state;
  }
  // In one piece, or round the end and on from the beginning.
  const size_t used =
      std::min<size_t>(d.capacity, size_t(state.first) + size_t(state.count));
  state.particles.resize(used);
  std::memcpy(state.particles.data(), bytes.data(), used * sizeof(Particle));
  const auto isIn = [&](size_t slot) {
    return (slot + d.capacity - state.first) % d.capacity < state.count;
  };
  for (size_t slot = 0; slot < used; ++slot)
    if (Particle &one = state.particles[slot];
        !isIn(slot) || !(one.age < one.life))
      one = {};
  if (d.trailPoints() == 0 || !d.trails || !d.trails->read(bytes))
    return state;
  state.trails.resize(used * kTrailPoints);
  static_assert(sizeof(PhVector3f) == kTrailPointBytes);
  std::memcpy(state.trails.data(), bytes.data(),
              state.trails.size() * kTrailPointBytes);
  // What is left of others there is nothing to anyone.
  for (size_t slot = 0; slot < used; ++slot)
    if (!(state.particles[slot].life > 0.0f))
      std::fill_n(state.trails.begin() + std::ptrdiff_t(slot * kTrailPoints),
                  kTrailPoints, PhVector3f(0.0f, 0.0f, 0.0f));
  return state;
}

bool PhParticleSystem::showState(const State &state, float later) {
  Impl &d = *_impl;
  clear();
  PhGpuDevice *const device = gpuDevice();
  if (state.count == 0)
    return true;
  const size_t used = state.particles.size();
  if (!device || state.capacity == 0 ||
      state.capacity > uint32_t(PhParticleSettings::MaxParticles) ||
      state.first >= state.capacity || state.count > state.capacity ||
      used > state.capacity || used == 0 || !(state.stepSeconds > 0.0))
    return false;
  d.capacity = state.capacity;
  d.seed = state.seed;
  d.planned = state.steps;
  d.stepSeconds = state.stepSeconds;
  d.sinceStep = state.since + later;
  if (!d.ensureGpu(*device) ||
      !d.particles->update(
          PhByteArray(reinterpret_cast<const uint8_t *>(state.particles.data()),
                      used * sizeof(Particle))))
    return false;
  if (d.trailPoints() > 0) {
    // Without any written down, each is where its particle is, and none shows.
    std::vector<PhVector3f> still;
    if (state.trails.size() != used * kTrailPoints)
      for (const Particle &one : state.particles)
        still.insert(still.end(), kTrailPoints,
                     {one.position[0], one.position[1], one.position[2]});
    const auto &trails = still.empty() ? state.trails : still;
    if (!d.trails->update(
            PhByteArray(reinterpret_cast<const uint8_t *>(trails.data()),
                        trails.size() * kTrailPointBytes)))
      return false;
  }
  d.drawnSlot = state.first;
  d.drawnCount = state.count;
  return true;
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
  _impl->notes.reset();
  _impl->stirred.reset();
  _impl->events.release();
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

  PhEnum<PhParticleMatter>("ParticleMatter")
      .module("Render")
      .value("None", PhParticleMatter::None)
      .value("Liquid", PhParticleMatter::Liquid)
      .value("Sand", PhParticleMatter::Sand)
      .value("Snow", PhParticleMatter::Snow)
      .value("Mud", PhParticleMatter::Mud)
      .value("Jelly", PhParticleMatter::Jelly);

  PhEnum<PhParticleEvent>("ParticleEvent")
      .module("Render")
      .value("Alive", PhParticleEvent::Alive)
      .value("Death", PhParticleEvent::Death)
      .value("Hit", PhParticleEvent::Hit)
      .value("Splash", PhParticleEvent::Splash);

  PhEnum<PhParticleBlend>("ParticleBlend")
      .module("Render")
      .value("Additive", PhParticleBlend::Additive)
      .value("Alpha", PhParticleBlend::Alpha);
}
