#include "render/PhFur.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhFieldBuffer.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhParticleEntries.hpp"
#include "render/PhSight.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <numbers>
#include <span>

#include <Eigen/Dense>

namespace {

using Root = PhFurRoots::Root;
constexpr uint32_t kThreads = 64;
// Groups along the first of the two ways strands are counted.
constexpr uint32_t kGroupsAcross = 1024;
// fur.comp.hlsl's kGuideBytes.
constexpr uint64_t kGuideBytes = 32 * PhFurRoots::Knots + 16;
// A step of the swinging, and how many a frame has at most.
constexpr double kStep = 1.0 / 120.0;
constexpr int kMostSteps = 8;

// fur.comp.hlsl's.
struct FurBlock {
  float model[16];
  uint32_t counts[4];
  float lengths[4];
  float clumps[4];
  float curls[4];
  float rootColor[4];
  float tipColor[4];
  float gravity[4];
  float swings[4];
  uint32_t steps[4];
  float moment[4];
  bool operator==(const FurBlock &) const = default;
};
static_assert(sizeof(FurBlock) == 224);

// fur_light.comp.hlsl's.
struct LightBlock {
  float corner[4];
  uint32_t cells[4];
  uint32_t counts[4];
  float weighs[4];
};
static_assert(sizeof(LightBlock) == 64);
// Cells along the longest side of its grid.
constexpr int kMostCells = 64;
// Strands that it is filled by, at most: they stand for the others.
constexpr uint32_t kMostFilled = 40000;

struct MotionBlock {
  PhFur::ViewBlock view;
  float before[16];
  float metres[4];
};
static_assert(sizeof(MotionBlock) == 192);

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

// ── The shaders, for the whole process ──────────────────────────────────────

struct Stages {
  std::mutex mutex;
  PhGpuServer *teardownServer = nullptr;
  std::unique_ptr<PhGpuComputePipeline> swing, place;
  std::unique_ptr<PhGpuComputePipeline> clear, fill, sum, show;
  std::unique_ptr<PhGpuShader> depthShader, motionShader;
  std::unique_ptr<PhGpuPipeline> depth, motion;

  void drop() {
    swing.reset();
    place.reset();
    clear.reset();
    fill.reset();
    sum.reset();
    show.reset();
    depth.reset();
    motion.reset();
    depthShader.reset();
    motionShader.reset();
  }
};

Stages &stages() {
  static Stages all;
  return all;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

struct Binds {
  uint32_t samplers = 0, read = 0, written = 0, textures = 0;
};
std::unique_ptr<PhGpuComputePipeline>
computeStage(PhGpuDevice &device, const std::string &name, Binds binds) {
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/fur_" + name + ".comp.spv";
  desc.samplers = binds.samplers;
  desc.readOnlyStorageBuffers = binds.read;
  desc.readWriteStorageBuffers = binds.written;
  desc.readWriteStorageTextures = binds.textures;
  desc.uniformBuffers = 1;
  desc.threadsX = binds.textures > 0 ? 4 : kThreads;
  desc.threadsY = desc.threadsZ = binds.textures > 0 ? 4 : 1;
  auto made = device.newComputePipeline();
  return made->create(desc) ? std::move(made) : nullptr;
}

std::unique_ptr<PhGpuPipeline>
bandPipeline(PhGpuDevice &device, std::unique_ptr<PhGpuShader> &shader,
             const char *vertex, const char *fragment, uint32_t buffers,
             bool isMotion) {
  auto made = device.newShader();
  if (!made->loadVertexBytecodeFromFile(vertex) ||
      !made->loadFragmentBytecodeFromFile(fragment))
    return nullptr;
  made->setVertexUniformBufferCount(1);
  made->setVertexStorageBufferCount(buffers);
  if (!made->create() || !made->isValid())
    return nullptr;
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = made.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleStrip;
  if (isMotion)
    desc.colorAttachmentFormats = {PhMotionFormat};
  else
    phLeaveMark(desc);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.cullMode = PhGpuCullMode::None;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  shader = std::move(made);
  return pipeline;
}

// Those there are, made when they are first asked for.
bool ensure(Stages &all) {
  std::lock_guard lock(all.mutex);
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Stages &dropped = stages();
      std::lock_guard held(dropped.mutex);
      dropped.drop();
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuDevice &device = *server->device();
  const auto ensureStage = [&](auto &stage, const char *name, Binds binds) {
    if (!stage)
      stage = computeStage(device, name, binds);
    return stage != nullptr;
  };
  const bool areThere =
      ensureStage(all.swing, "swing", {.read = 6, .written = 2}) &&
      ensureStage(all.place, "place",
                  {.samplers = 2, .read = 5, .written = 2}) &&
      ensureStage(all.clear, "light_clear", {.written = 1}) &&
      ensureStage(all.fill, "light_fill", {.read = 2, .written = 1}) &&
      ensureStage(all.sum, "light_sum", {.read = 1, .written = 1}) &&
      ensureStage(all.show, "light_show", {.read = 1, .textures = 2});
  if (!all.depth)
    all.depth =
        bandPipeline(device, all.depthShader, "exe://shader/fur_depth.vert.spv",
                     "exe://shader/projector_depth.frag.spv", 2, false);
  if (!all.motion)
    all.motion = bandPipeline(device, all.motionShader,
                              "exe://shader/fur_motion.vert.spv",
                              "exe://shader/mesh_motion.frag.spv", 3, true);
  return areThere && all.depth && all.motion;
}

bool room(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
          uint64_t bytes) {
  if (buffer && buffer->size() >= bytes)
    return true;
  auto made = device.newBuffer();
  made->setType(PhGpuBufferType::Storage);
  made->setSize(static_cast<uint32_t>(bytes));
  if (!made->create())
    return false;
  buffer = std::move(made);
  return true;
}

template <typename T>
bool fill(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
          const std::vector<T> &values, size_t least = 1) {
  if (!room(device, buffer, std::max(values.size(), least) * sizeof(T)))
    return false;
  return values.empty() || buffer->update(PhByteArray(
                               reinterpret_cast<const uint8_t *>(values.data()),
                               values.size() * sizeof(T)));
}

template <typename T>
std::vector<T> readAll(const PhGpuBuffer &buffer, size_t count) {
  std::vector<uint8_t> bytes;
  std::vector<T> all;
  if (!buffer.read(bytes))
    return all;
  all.resize(std::min(count, bytes.size() / sizeof(T)));
  std::memcpy(static_cast<void *>(all.data()), bytes.data(),
              all.size() * sizeof(T));
  return all;
}

} // namespace

struct PhFur::Impl {
  std::shared_ptr<const PhFurRoots> roots;
  bool isUploaded = false;
  Style style;
  uint32_t count = 0; // placed
  uint64_t version = 1;
  float metre = 1.0f; // how long the guides are, in the middle

  std::unique_ptr<PhGpuBuffer> strandRoots, guideRoots, shapes;
  std::unique_ptr<PhGpuBuffer> guides, sways;
  // Where the points are, and where they were before that.
  std::unique_ptr<PhGpuBuffer> points, pointsBefore, strands;
  bool hasBefore = false;
  double placedAt = 0.0, beforeAt = 0.0;
  double askedAt = -1.0; // the last update()
  PhAABB skinBounds;

  // Of Depths.
  std::unique_ptr<PhGpuBuffer> dense, sums;
  std::unique_ptr<PhGpuTexture> ahead, behind;
  std::unique_ptr<PhGpuSampler> ending;
  PhVector3f corner = PhVector3f::Zero();
  float cell = 0.0f;
  std::array<uint32_t, 3> cells{};
  bool isLit = false;

  std::unique_ptr<PhGpuTexture> none;
  std::unique_ptr<PhGpuSampler> noneSampler;

  bool isSwinging = false;
  std::vector<PhParticleSystem::Collider> lastColliders;
  std::vector<PhParticleSystem::Force> lastForces;
  std::unique_ptr<PhGpuBuffer> colliderBuffer, forceBuffer;
  PhFieldBuffer fields;

  // What it was last placed by.
  struct Placed {
    FurBlock block{};
    const PhGpuBuffer *vertices = nullptr;
    uint64_t version = 0;
    Map lengths, colors;
    bool operator==(const Placed &) const = default;
  };
  std::optional<Placed> placedFor;

  bool upload(PhGpuDevice &device);
  bool light(PhGpuDevice &device, PhGpuCommandBuffer &commands,
             const PhAABB &bounds, float reach);
  bool swingOn(PhGpuDevice &device, PhGpuCommandBuffer &commands,
               const Skin &skin, FurBlock &block, const Swing &swing,
               double time, double passed);
};

PhFur::PhFur() : _impl(std::make_unique<Impl>()) {}
PhFur::~PhFur() = default;

void PhFur::setRoots(std::shared_ptr<const PhFurRoots> roots) {
  Impl &d = *_impl;
  if (d.roots == roots)
    return;
  // Those that swung are others now only where there are more or fewer.
  if (!roots || !d.roots || roots->guides().size() != d.roots->guides().size())
    d.isSwinging = false;
  d.roots = std::move(roots);
  d.isUploaded = false;
  d.hasBefore = false;
  d.placedFor.reset();
  d.count = 0;
  ++d.version;
}

const std::shared_ptr<const PhFurRoots> &PhFur::roots() const {
  return _impl->roots;
}

void PhFur::rest() {
  _impl->isSwinging = false;
  _impl->lastColliders.clear();
  _impl->lastForces.clear();
}

uint64_t PhFur::version() const { return _impl->version; }
uint32_t PhFur::strandCount() const { return _impl->count; }
uint32_t PhFur::pointCount() const { return _impl->style.points; }

float PhFur::height() const {
  const Impl &d = *_impl;
  if (!d.roots || d.roots->shapes().empty())
    return 0.0f;
  // Of the first few: they are of all of it.
  const size_t some = std::min<size_t>(d.roots->shapes().size(), 64);
  float high = 0.0f;
  for (size_t i = 0; i < some; ++i) {
    float most = 0.0f;
    for (const PhVector4f &knot : d.roots->shapes()[i])
      most = std::max(most, knot.y());
    high += most / float(some);
  }
  return std::max(high, 0.02f) * d.metre * (1.0f - 0.5f * d.style.lengthSpread);
}

float PhFur::thickness(float width) const {
  const Impl &d = *_impl;
  if (!d.roots || !(d.roots->area() > 0.0f))
    return 0.0f;
  // Of a strand, seen from above, as much as lies across that way.
  return float(d.roots->strands().size()) / d.roots->area() * width * d.metre *
         (1.0f - 0.5f * d.style.lengthSpread) * 0.6f;
}

float PhFur::reach() const {
  const Impl &d = *_impl;
  if (!d.roots)
    return 0.0f;
  float longest = d.style.length;
  if (d.roots->areMetres()) {
    longest = 0.0f;
    for (const Root &guide : d.roots->guides())
      longest = std::max(longest, guide.length * d.style.lengthScale);
  }
  return longest + 2.0f * (d.style.curl + d.style.frizz);
}

bool PhFur::Impl::upload(PhGpuDevice &device) {
  if (isUploaded)
    return true;
  const size_t guideCount = roots->guides().size();
  if (!fill(device, strandRoots, roots->strands()) ||
      !fill(device, guideRoots, roots->guides()) ||
      !fill(device, shapes, roots->shapes()) ||
      !room(device, guides, guideCount * kGuideBytes) ||
      !room(device, sways, guideCount * PhFurRoots::Knots * 16))
    return false;
  if (!none) {
    auto texture = device.newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setUsage(PhGpuTextureUsage::Sampler);
    texture->setSize(1, 1);
    texture->setMipLevels(1);
    auto sampler = device.newSampler();
    if (!texture->create() || !sampler->create())
      return false;
    PhImage white(1, 1, PhImage::Format::RGBA8);
    white.fill(255, 255, 255, 255);
    const auto commands = device.acquireCommandBuffer();
    if (!commands || !commands->isValid())
      return false;
    texture->uploadFromImage(*commands, white);
    if (!commands->submit())
      return false;
    noneSampler = std::move(sampler);
    none = std::move(texture);
  }
  isUploaded = true;
  return true;
}

bool PhFur::Impl::swingOn(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                          const Skin &skin, FurBlock &block, const Swing &swing,
                          double time, double passed) {
  std::vector<PhParticleSystem::Collider> colliders = swing.colliders;
  std::erase_if(colliders, [](const auto &collider) {
    return !collider.matrix.toEigen().inverse().allFinite();
  });
  colliders.resize(std::min(colliders.size(), PhParticleSystem::MaxColliders));
  std::vector<PhParticleSystem::Force> forces = swing.forces;
  // Only the GPU has the air of a volume, and in a buffer of its own.
  std::erase_if(forces, [](const auto &force) {
    return force.force.kind == PhParticleForceKind::Field;
  });
  forces.resize(std::min(forces.size(), PhParticleSystem::MaxForces));
  phHoldFields(fields, colliders, forces);
  std::vector<PhColliderEntry> meets;
  for (const auto &collider : colliders)
    if (const auto entry =
            phEntryOf(collider, phPlaceBefore(lastColliders, collider), fields))
      meets.push_back(*entry);
  std::vector<PhForceEntry> pulls;
  for (const auto &force : forces)
    if (const auto entry =
            phEntryOf(force, phPlaceBefore(lastForces, force), fields))
      pulls.push_back(*entry);
  if (!fields.upload(device) ||
      !fill(device, colliderBuffer, meets, PhParticleSystem::MaxColliders) ||
      !fill(device, forceBuffer, pulls, PhParticleSystem::MaxForces))
    return false;

  const int steps =
      std::clamp(int(std::ceil(passed / kStep - 1e-3)), 1, kMostSteps);
  const double step = std::min(passed / steps, 2.0 * kStep);
  const auto hard = [](float times) {
    const float way = 2.0f * std::numbers::pi_v<float> * std::max(times, 0.0f);
    return way * way;
  };
  for (int i = 0; i < 3; ++i)
    block.gravity[i] = swing.gravity[i];
  block.gravity[3] = float(step);
  block.swings[0] = hard(swing.stiffness);
  block.swings[1] = hard(swing.tipStiffness);
  block.swings[2] = std::exp(-std::max(swing.damping, 0.0f) * float(step));
  block.swings[3] = swing.thickness;
  block.steps[0] = uint32_t(steps);
  block.steps[1] = uint32_t(meets.size());
  block.steps[2] = uint32_t(pulls.size());
  block.steps[3] = isSwinging ? 0 : 1;
  block.moment[0] = float(time);
  block.moment[1] = float(1.0 / std::max(passed, 1e-6));
  const uint32_t strandsAll = block.counts[0];
  block.counts[0] = uint32_t(roots->guides().size());

  PhGpuBuffer *const written[] = {guides.get(), sways.get()};
  if (!commands.beginComputePass(std::span<PhGpuBuffer *const>(written), true))
    return false;
  commands.bindComputePipeline(*stages().swing);
  PhGpuBuffer *const read[] = {guideRoots.get(),  skin.vertices,
                               shapes.get(),      colliderBuffer.get(),
                               forceBuffer.get(), fields.buffer()};
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, bytesOf(block));
  commands.dispatch((block.counts[0] + kThreads - 1) / kThreads);
  commands.endComputePass();
  block.counts[0] = strandsAll;
  isSwinging = true;
  lastColliders = std::move(colliders);
  lastForces = std::move(forces);
  return true;
}

PhAABB PhFur::bounds() const {
  PhAABB bounds = _impl->skinBounds;
  if (_impl->count == 0 || !bounds.isValid())
    return {};
  const float far = reach();
  const PhVector3f out(far, far, far);
  bounds.min = PhVector3f(bounds.min - out);
  bounds.max = PhVector3f(bounds.max + out);
  return bounds;
}

PhFur::Depths PhFur::depths() const {
  const Impl &d = *_impl;
  Depths depths;
  depths.ahead = d.ahead.get();
  depths.behind = d.behind.get();
  depths.sampler = d.ending.get();
  depths.isThere = d.isLit;
  depths.corner = d.corner;
  for (int i = 0; i < 3; ++i)
    depths.size[i] = float(d.cells[size_t(i)]) * d.cell;
  return depths;
}

// The grid of Depths, where it is of any use.
bool PhFur::Impl::light(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                        const PhAABB &bounds, float reach) {
  isLit = false;
  std::array<uint32_t, 3> wanted{1, 1, 1};
  PhVector3f from = PhVector3f::Zero();
  float size = 1.0f;
  bool isOfUse = false;
  if (roots->isDraped() && bounds.isValid()) {
    const PhVector3f whole(bounds.max - bounds.min);
    const float longest = std::max({whole.x(), whole.y(), whole.z()});
    // In steps, and in the same places: one that grew with each move would
    // flicker.
    size = std::exp2(
        std::ceil(4.0f * std::log2(longest / float(kMostCells - 3))) / 4.0f);
    isOfUse = std::isfinite(size) && size > 0.0f && reach > 6.0f * size;
    for (int i = 0; i < 3 && isOfUse; ++i) {
      from[i] = (std::floor(bounds.min[i] / size) - 1.0f) * size;
      wanted[size_t(i)] = uint32_t(std::clamp(
          int(std::ceil((bounds.max[i] - from[i]) / size)) + 1, 1, kMostCells));
    }
    if (!isOfUse)
      wanted = {1, 1, 1};
  }
  if (!ending) {
    auto sampler = device.newSampler();
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return false;
    ending = std::move(sampler);
  }
  if (!ahead || !behind || wanted != cells) {
    std::unique_ptr<PhGpuTexture> made[2];
    for (auto &texture : made) {
      texture = device.newTexture();
      texture->setType(PhGpuTextureType::Texture3D);
      texture->setFormat(PhGpuTextureFormat::RGBA16F);
      texture->setSize(wanted[0], wanted[1], wanted[2]);
      texture->setMipLevels(1);
      texture->setUsage(PhGpuTextureUsage::Sampler |
                        PhGpuTextureUsage::ComputeStorageWrite);
      if (!texture->create())
        return false;
    }
    ahead = std::move(made[0]);
    behind = std::move(made[1]);
  }
  cells = wanted;
  corner = from;
  cell = size;
  if (!isOfUse)
    return true;

  const uint32_t all = cells[0] * cells[1] * cells[2];
  if (!room(device, dense, uint64_t(all) * 4) ||
      !room(device, sums, uint64_t(all) * 12))
    return false;
  LightBlock block{};
  for (int i = 0; i < 3; ++i) {
    block.corner[i] = corner[i];
    block.cells[i] = cells[size_t(i)];
  }
  block.corner[3] = cell;
  const uint32_t filled = std::min(uint32_t(count), kMostFilled);
  block.counts[0] = style.points;
  const float across = 1.0f / (cell * cell);
  block.weighs[0] = float(count) / float(filled) * across;
  // Dark, however thin its strands are.
  block.weighs[1] =
      std::min(roots->area() / float(filled) * across, 1.0f) * 300000.0f;

  Stages &with = stages();
  const auto run = [&](PhGpuComputePipeline &stage, PhGpuBuffer &into,
                       bool inPlace, std::span<PhGpuBuffer *const> read,
                       uint32_t last, uint32_t threads) {
    PhGpuBuffer *const written[] = {&into};
    if (!commands.beginComputePass(std::span<PhGpuBuffer *const>(written),
                                   inPlace))
      return false;
    commands.bindComputePipeline(stage);
    if (!read.empty())
      commands.bindComputeStorageBuffers(0, read);
    block.cells[3] = last;
    commands.pushComputeUniformData(0, bytesOf(block));
    const uint32_t groups = (threads + kThreads - 1) / kThreads;
    commands.dispatch(std::min(groups, kGroupsAcross),
                      (groups + kGroupsAcross - 1) / kGroupsAcross);
    commands.endComputePass();
    return true;
  };
  PhGpuBuffer *const placed[] = {points.get(), strands.get()};
  PhGpuBuffer *const found[] = {dense.get()};
  if (!run(*with.clear, *dense, false, {}, 0, all) ||
      !run(*with.fill, *dense, true, placed, filled, filled))
    return false;
  for (uint32_t axis = 0; axis < 3; ++axis)
    if (!run(*with.sum, *sums, axis > 0, found, axis,
             cells[(axis + 1) % 3] * cells[(axis + 2) % 3]))
      return false;
  const PhGpuStorageTextureTarget shown[] = {{ahead.get()}, {behind.get()}};
  if (!commands.beginComputePass(shown, {}))
    return false;
  commands.bindComputePipeline(*with.show);
  PhGpuBuffer *const summed[] = {sums.get()};
  commands.bindComputeStorageBuffers(0, summed);
  commands.pushComputeUniformData(0, bytesOf(block));
  commands.dispatch((cells[0] + 3) / 4, (cells[1] + 3) / 4, (cells[2] + 3) / 4);
  commands.endComputePass();
  isLit = true;
  return true;
}

bool PhFur::update(const Skin &skin, const Style &style, const Swing &swing,
                   const Map &lengths, const Map &colors, double time,
                   double passed) {
  Impl &d = *_impl;
  const double askedBefore = std::exchange(d.askedAt, time);
  d.style = style;
  d.style.points = std::clamp(style.points, LeastPoints, MostPoints);
  d.skinBounds = skin.bounds;
  if (!d.roots || !skin.vertices || !skin.vertices->isValid()) {
    if (std::exchange(d.count, 0) != 0)
      ++d.version;
    d.placedFor.reset();
    return true;
  }
  const bool areMetres = d.roots->areMetres();
  d.metre = style.length;
  if (areMetres) {
    double all = 0.0;
    for (const Root &guide : d.roots->guides())
      all += guide.length;
    d.metre = float(all / double(d.roots->guides().size())) * style.lengthScale;
  }
  const uint64_t count =
      std::min<uint64_t>(d.roots->strands().size(), MostInAll / d.style.points);

  Impl::Placed wanted;
  wanted.vertices = skin.vertices;
  wanted.version = skin.version;
  wanted.lengths = lengths.texture && lengths.sampler ? lengths : Map();
  wanted.colors = colors.texture && colors.sampler ? colors : Map();
  FurBlock &block = wanted.block;
  std::memcpy(block.model, skin.matrix.data(), sizeof(block.model));
  block.counts[0] = uint32_t(count);
  block.counts[1] = d.style.points;
  block.counts[2] = skin.layout == PhMeshVertexLayout::Packed;
  const bool isLinear = wanted.colors.texture &&
                        phHoldsLinearLight(wanted.colors.texture->format());
  block.counts[3] = (swing.isOn ? 1u : 0u) | (areMetres ? 2u : 0u) |
                    (wanted.lengths.texture ? 4u : 0u) |
                    (wanted.colors.texture ? 8u : 0u) | (isLinear ? 16u : 0u);
  block.lengths[0] = areMetres ? style.lengthScale : style.length;
  block.lengths[1] = std::clamp(style.lengthSpread, 0.0f, 1.0f);
  block.lengths[2] = height() / std::max(d.metre, 1e-9f);
  block.clumps[0] = std::clamp(style.clump, 0.0f, 1.0f);
  block.clumps[1] = std::max(style.clumpShape, 0.01f);
  block.curls[0] = style.curl;
  block.curls[1] = style.curlTurns;
  block.curls[2] = std::clamp(style.curlSpread, 0.0f, 1.0f);
  block.curls[3] = style.frizz;
  block.rootColor[3] = std::clamp(style.colorSpread, 0.0f, 1.0f);

  // While no time passes nothing swings.
  const bool swings = swing.isOn && (passed > 0.0 || !d.isSwinging);
  if (!swing.isOn)
    rest();
  if (!swings && d.placedFor == wanted)
    return true;

  PhGpuDevice *device = gpuDevice();
  const uint64_t bytes = count * d.style.points * 16;
  if (!device || !ensure(stages()) || !d.upload(*device))
    return false;
  // Those drawn last are where they were. Of as many others there is no before.
  const bool isAlike = d.count == count && d.points && d.placedFor &&
                       d.placedFor->block.counts[1] == d.style.points;
  // Once more for the same moment, it came from where it did.
  if (!isAlike || d.placedAt != time) {
    std::swap(d.points, d.pointsBefore);
    d.hasBefore = isAlike;
    d.beforeAt = askedBefore;
  }
  d.count = 0;
  d.placedFor.reset();
  ++d.version;
  if (d.points && d.points->size() > 4 * bytes)
    d.points.reset();
  if (!room(*device, d.points, bytes) ||
      !room(*device, d.strands, count * sizeof(Strand)))
    return false;
  auto commands = device->acquireCommandBuffer();
  if (!commands || !commands->isValid())
    return false;
  if (swings && !d.swingOn(*device, *commands, skin, block, swing, time,
                           std::max(passed, 1e-4)))
    return false;

  PhGpuBuffer *const written[] = {d.points.get(), d.strands.get()};
  if (!commands->beginComputePass(std::span<PhGpuBuffer *const>(written)))
    return false;
  commands->bindComputePipeline(*stages().place);
  const auto bindMap = [&](uint32_t slot, const Map &map) {
    commands->bindComputeSampler(slot, map.texture ? *map.texture : *d.none,
                                 map.texture ? *map.sampler : *d.noneSampler);
  };
  bindMap(0, wanted.lengths);
  bindMap(1, wanted.colors);
  PhGpuBuffer *const read[] = {d.strandRoots.get(), skin.vertices,
                               d.shapes.get(), d.guideRoots.get(),
                               d.sways.get()};
  commands->bindComputeStorageBuffers(0, read);
  commands->pushComputeUniformData(0, bytesOf(block));
  const uint32_t groups = uint32_t((count + kThreads - 1) / kThreads);
  commands->dispatch(std::min(groups, kGroupsAcross),
                     (groups + kGroupsAcross - 1) / kGroupsAcross);
  commands->endComputePass();
  d.count = uint32_t(count);
  if (!d.light(*device, *commands, bounds(), reach()) ||
      !commands->submit(false)) {
    d.count = 0;
    return false;
  }
  // That it swings is no reason to place it again while it is paused.
  for (float (&part)[4] : {std::ref(block.gravity), std::ref(block.swings),
                           std::ref(block.moment)})
    std::ranges::fill(part, 0.0f);
  std::ranges::fill(block.steps, 0u);
  d.placedFor = wanted;
  d.placedAt = time;
  return true;
}

// ── Drawing ─────────────────────────────────────────────────────────────────

PhFur::ViewBlock PhFur::blockOf(const View &view) const {
  ViewBlock block{};
  std::memcpy(block.viewProjection, view.viewProjection.data(),
              sizeof(block.viewProjection));
  const Eigen::Matrix4f vp = view.viewProjection.toEigen();
  if (const PhSight sight(view.viewProjection); sight.flat) {
    for (int i = 0; i < 3; ++i)
      block.eye[i] = -sight.forward[i];
  } else {
    // All that goes through there is nowhere in the picture.
    const Eigen::Vector4f eye = vp.inverse() * Eigen::Vector4f(0, 0, 1, 0);
    for (int i = 0; i < 3; ++i)
      block.eye[i] = eye[i] / eye.w();
    block.eye[3] = 1.0f;
  }
  block.picture[0] = 0.5f * view.height * vp.row(1).head<3>().norm();
  block.picture[1] = view.leastWidth;
  block.picture[2] = float(_impl->count);
  block.picture[3] = float(_impl->style.points);
  block.widths[0] = view.width;
  block.widths[1] = std::clamp(view.tip, 0.0f, 1.0f);
  const Share share = shareOf(view);
  block.widths[2] = float(_impl->count) / float(std::max(share.strands, 1u));
  block.widths[3] = float(share.stride);
  return block;
}

void PhFur::bindStrands(PhGpuCommandBuffer &commands) const {
  PhGpuBuffer *const both[] = {_impl->points.get(), _impl->strands.get()};
  commands.bindVertexStorageBuffers(0, both);
}

PhFur::Share PhFur::shareOf(const View &view) const {
  const Impl &d = *_impl;
  Share drawn{d.count, 1};
  if (!view.bounds.isValid() || !(view.leastWidth > 0.0f))
    return drawn;
  const Eigen::Matrix4f vp = view.viewProjection.toEigen();
  const Eigen::RowVector3f down = vp.row(3).head<3>();
  const Eigen::Vector3f least = view.bounds.min.toEigen(),
                        most = view.bounds.max.toEigen();
  const float far = down.dot(0.5f * (least + most)) + vp(3, 3);
  const float half = down.cwiseAbs().dot(0.5f * (most - least));
  // The nearest of the box is mostly empty. What is nearer than this has as
  // many as there, each wider than it would have to be.
  const float near = std::max(far - half, 0.6f * far);
  if (!(near > 1e-4f))
    return drawn;
  const float metre = 0.5f * view.height * vp.row(1).head<3>().norm() / near;
  const float share = view.width * metre / view.leastWidth;
  if (share < 1.0f)
    drawn.strands =
        std::min(uint32_t(double(d.count) * double(share)) + 1, d.count);
  // Nor is a piece of one shorter than this to be seen.
  const float piece = d.metre / float(d.style.points - 1) * metre;
  while (float(drawn.stride) * piece < 3.0f &&
         (d.style.points - 1) / (drawn.stride * 2) >= 3)
    drawn.stride *= 2;
  return drawn;
}

void PhFur::draw(PhGpuCommandBuffer &commands, const View &view) const {
  const Impl &d = *_impl;
  if (d.count == 0)
    return;
  const Share share = shareOf(view);
  const uint32_t points =
      (d.style.points - 1 + share.stride - 1) / share.stride + 1;
  commands.draw(2 * points, share.strands);
}

void PhFur::drawDepth(PhGpuCommandBuffer &commands, const View &view) const {
  if (_impl->count == 0 || !stages().depth)
    return;
  commands.bindGraphicsPipeline(*stages().depth);
  commands.pushVertexUniformData(0, bytesOf(blockOf(view)));
  bindStrands(commands);
  draw(commands, view);
}

bool PhFur::hasMoved(double time, double before) const {
  const Impl &d = *_impl;
  return d.count > 0 && d.hasBefore && d.placedAt == time &&
         d.beforeAt == before;
}

void PhFur::drawMotion(PhGpuCommandBuffer &commands, const View &view,
                       const PhMotionView &motion) const {
  const Impl &d = *_impl;
  if (d.count == 0 || !d.hasBefore || !stages().motion)
    return;
  MotionBlock block{};
  block.view = blockOf(view);
  std::memcpy(block.before, motion.previous.data(), sizeof(block.before));
  const Eigen::Vector3f ahead = motion.ahead.toEigen();
  for (int i = 0; i < 3; ++i)
    block.metres[i] = ahead[i];
  block.metres[3] = -ahead.dot(motion.eye.toEigen());
  commands.bindGraphicsPipeline(*stages().motion);
  commands.pushVertexUniformData(0, bytesOf(block));
  PhGpuBuffer *const all[] = {d.points.get(), d.strands.get(),
                              d.pointsBefore.get()};
  commands.bindVertexStorageBuffers(0, all);
  draw(commands, view);
}

std::vector<PhVector4f> PhFur::readPoints() const {
  const Impl &d = *_impl;
  return d.count
             ? readAll<PhVector4f>(*d.points, size_t(d.count) * d.style.points)
             : std::vector<PhVector4f>();
}

std::vector<PhFur::Strand> PhFur::readStrands() const {
  return _impl->count ? readAll<Strand>(*_impl->strands, _impl->count)
                      : std::vector<Strand>();
}

void PhFur::release() {
  auto roots = _impl->roots;
  const uint64_t version = _impl->version + 1;
  _impl = std::make_unique<Impl>();
  _impl->roots = std::move(roots);
  _impl->version = version;
}
