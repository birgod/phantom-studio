#include "render/PhMeshCopies.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhGpuSort.hpp"
#include "render/PhSight.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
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
  uint32_t window[4];
  float own[16];
  bool operator==(const PlaceUniform &) const = default;
};
static_assert(sizeof(PlaceUniform) == 240);

// As shader/copy_effectors.hlsli reads it.
struct EffectorEntry {
  float toFrame[12];
  float halfSize[3];
  float kind;
  float area;
  float falloff;
  float outside;
  float strength;
  float offset[3];
  float colorAmount;
  float rotation[3];
  uint32_t seed;
  float scale[3];
  float rings;
  float color[4];
  float size;
  float gone;
  float more[2];
  bool operator==(const EffectorEntry &) const = default;
};
static_assert(sizeof(EffectorEntry) == 160);

// 0 of what is no number, too.
float light(float signal) { return std::pow(std::max(0.0f, signal), 2.2f); }

EffectorEntry entryOf(const PhMeshCopies::Effector &placed) {
  const PhCopyEffector &e = placed.effector;
  EffectorEntry entry{};
  const Eigen::Matrix4f toFrame = placed.matrix.toEigen().inverse();
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      entry.toFrame[row * 4 + column] = toFrame(row, column);
  for (int i = 0; i < 3; ++i) {
    entry.halfSize[i] = std::max(placed.halfSize[i], 1e-4f);
    entry.offset[i] = e.offset[i];
    entry.rotation[i] = e.rotation[i] * std::numbers::pi_v<float> / 180.0f;
    entry.scale[i] = e.scale[i];
  }
  entry.kind = static_cast<float>(e.kind);
  entry.area = static_cast<float>(e.area);
  entry.falloff = std::clamp(e.falloff, 0.0f, 1.0f);
  entry.outside = e.outside ? 1.0f : 0.0f;
  entry.strength = e.strength;
  entry.colorAmount = e.colorAmount;
  entry.seed = static_cast<uint32_t>(e.seed);
  entry.rings = e.rings ? 1.0f : 0.0f;
  entry.color[0] = light(e.color.r);
  entry.color[1] = light(e.color.g);
  entry.color[2] = light(e.color.b);
  entry.color[3] = std::clamp(e.color.a, 0.0f, 1.0f);
  entry.size = std::max(e.size, 1e-3f);
  // Whole waves gone by are left out: a show that has run for hours has as
  // smooth a wave as one that begins.
  const double gone = placed.time * e.speed;
  entry.gone = static_cast<float>(
      e.kind == PhCopyEffectorKind::Wave ? gone - std::floor(gone) : gone);
  // Where a sound's bands and which picture is said by whoever puts them there.
  if (e.kind == PhCopyEffectorKind::Sound) {
    entry.gone = static_cast<float>(e.along);
  } else if (e.kind == PhCopyEffectorKind::Picture) {
    entry.size = std::max(e.pictureSize.x(), 1e-3f);
    entry.gone = std::max(e.pictureSize.y(), 1e-3f);
    entry.more[0] = static_cast<float>(PhMeshCopies::MaxPictures); // none
  }
  return entry;
}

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
enum Program {
  PlaceAsTheyAre,
  PlaceOnMesh,
  PlaceOnPoints,
  PlaceOnParticles,
  Keys,
  Programs
};

struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, Programs> pipelines;
  // What is bound where there is no picture.
  std::unique_ptr<PhGpuTexture> blank;
  std::unique_ptr<PhGpuSampler> blankSampler;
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
      {"exe://shader/mesh_copies.comp.spv", 3},
      {"exe://shader/mesh_copies_mesh.comp.spv", 5},
      {"exe://shader/mesh_copies_points.comp.spv", 4},
      {"exe://shader/mesh_copies_particles.comp.spv", 4},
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
      dropped.blank.reset();
      dropped.blankSampler.reset();
      dropped.teardownServer = nullptr;
    });
  }
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = kShaders[program].path;
  desc.samplers = program == Keys ? 0 : PhMeshCopies::MaxPictures;
  desc.readOnlyStorageBuffers = kShaders[program].reads;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

// White, for where there is no picture to look at; nulls when the GPU would
// not. Whoever has a pipeline has seen to its teardown.
std::pair<PhGpuTexture *, PhGpuSampler *> blankPicture(PhGpuDevice &device) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (!cache.blank) {
    auto sampler = device.newSampler();
    auto made = device.newTexture();
    made->setType(PhGpuTextureType::Texture2D);
    made->setFormat(PhGpuTextureFormat::RGBA8);
    made->setUsage(PhGpuTextureUsage::Sampler);
    made->setSize(1, 1);
    made->setMipLevels(1);
    if (!sampler->create() || !made->create())
      return {};
    PhImage image(1, 1, PhImage::Format::RGBA8);
    image.fill(255, 255, 255, 255);
    const auto commands = device.acquireCommandBuffer();
    if (!commands || !commands->isValid())
      return {};
    made->uploadFromImage(*commands, image);
    if (!commands->submit())
      return {};
    cache.blankSampler = std::move(sampler);
    cache.blank = std::move(made);
  }
  return {cache.blank.get(), cache.blankSampler.get()};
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
  case Kind::Particles:
    return particles && count > 0 && alive > 0;
  }
  return false;
}

struct PhMeshCopies::Impl {
  std::vector<PhMeshCopy> copies;
  std::vector<uint32_t> numbers;
  bool uploaded = false;
  std::unique_ptr<PhGpuBuffer> given;
  std::unique_ptr<PhGpuBuffer> numbered;
  std::unique_ptr<PhGpuBuffer> effectors;
  std::unique_ptr<PhGpuBuffer> placed;
  std::unique_ptr<PhGpuBuffer> order;
  uint32_t count = 0;
  uint64_t version = 0;
  // Which of the copies the first of those placed is, and after how many they
  // begin again.
  uint32_t first = 0, round = 1;

  // Of the first `total`, those whose particles can be alive: from `first` on,
  // round to the first again.
  uint32_t onParticles(const Source &source, uint32_t total) {
    const uint32_t stride = std::max(source.stride, 1u);
    const auto from = [&](uint32_t slot) {
      const uint32_t number = (slot + stride - 1) / stride;
      return numbers.empty()
                 ? std::min(number, total)
                 : static_cast<uint32_t>(
                       std::lower_bound(numbers.begin(),
                                        numbers.begin() + total, number) -
                       numbers.begin());
    };
    const uint32_t begin = from(source.oldest);
    const uint32_t end = source.oldest + std::min(source.alive, source.count);
    first = begin % total;
    round = total;
    return end <= source.count ? from(end) - begin
                               : total - begin + from(end - source.count);
  }

  // What they were last placed and sorted for.
  struct Placed {
    PlaceUniform uniform;
    Source::Kind kind;
    PhGpuBuffer *from;
    uint64_t version;
    std::vector<EffectorEntry> effectors;
    std::vector<float> levels; // of those that go by a sound, one after another
    struct Picture {
      PhGpuTexture *texture = nullptr;
      PhGpuSampler *sampler = nullptr;
      uint64_t version = 0;
      bool operator==(const Picture &) const = default;
    };
    std::array<Picture, MaxPictures> pictures;
    bool operator==(const Placed &) const = default;
  };
  std::optional<Placed> placedFor;
  std::optional<KeysUniform> sortedFor;
};

PhMeshCopies::PhMeshCopies() : _impl(std::make_unique<Impl>()) {}
PhMeshCopies::~PhMeshCopies() = default;

void PhMeshCopies::setCopies(std::vector<PhMeshCopy> copies,
                             std::vector<uint32_t> numbers) {
  _impl->copies = std::move(copies);
  _impl->numbers = std::move(numbers);
  _impl->uploaded = false;
}

const std::vector<PhMeshCopy> &PhMeshCopies::copies() const {
  return _impl->copies;
}
const std::vector<uint32_t> &PhMeshCopies::numbers() const {
  return _impl->numbers;
}

uint32_t PhMeshCopies::numberOf(size_t i) const {
  const size_t at = (_impl->first + i) % _impl->round;
  return _impl->numbers.empty() ? static_cast<uint32_t>(at)
                                : _impl->numbers[at];
}

bool PhMeshCopies::place(const PhMatrix4f &node, uint32_t count,
                         const Source &source,
                         std::span<const Effector> effectors,
                         const PhMatrix4f &own) {
  Impl &d = *_impl;
  count = std::min(count, static_cast<uint32_t>(d.copies.size()));
  const bool numbered = d.numbers.size() == d.copies.size();
  d.first = 0;
  d.round = std::max(count, 1u);
  if (count > 0 && source.kind == Source::Kind::Particles && source.isReady())
    count = d.onParticles(source, count);
  if (count == 0 || !source.isReady()) {
    if (std::exchange(d.count, 0) != 0)
      ++d.version;
    d.placedFor.reset();
    d.sortedFor.reset();
    return true;
  }

  Impl::Placed wanted{};
  wanted.kind = source.kind;
  wanted.from = source.kind == Source::Kind::Mesh        ? source.vertices
                : source.kind == Source::Kind::Particles ? source.particles
                                                         : source.points;
  wanted.version = source.version;
  PlaceUniform &u = wanted.uniform;
  std::memcpy(u.node, node.data(), sizeof(u.node));
  std::memcpy(u.source, source.matrix.data(), sizeof(u.source));
  u.counts[0] = count;
  u.counts[1] = source.count;
  u.counts[2] = std::max(source.stride, 1u);
  u.counts[3] = source.seed;
  if (source.kind == Source::Kind::Particles) {
    u.window[0] = d.first;
    u.window[1] = d.round;
    u.window[2] = source.oldest;
    u.window[3] = source.alive;
  }
  std::memcpy(u.own, own.data(), sizeof(u.own));
  const bool moved = own != PhMatrix4f::Identity();
  u.how[0] = (source.colored ? 1 : 0) | (numbered ? 2 : 0) | (moved ? 4 : 0);
  u.how[1] = source.upright ? 1 : 0;
  u.how[2] = source.layout == PhPointLayout::Full ? 1 : 0;
  size_t pictures = 0;
  for (const Effector &each :
       effectors.first(std::min(effectors.size(), MaxEffectors))) {
    EffectorEntry entry = entryOf(each);
    if (each.effector.kind == PhCopyEffectorKind::Sound && each.levels) {
      entry.more[0] = static_cast<float>(wanted.levels.size());
      entry.more[1] = static_cast<float>(each.levels->size());
      wanted.levels.insert(wanted.levels.end(), each.levels->begin(),
                           each.levels->end());
    } else if (each.effector.kind == PhCopyEffectorKind::Picture &&
               each.texture && each.sampler && pictures < MaxPictures) {
      entry.more[0] = static_cast<float>(pictures);
      entry.more[1] =
          (phHoldsLinearLight(each.texture->format()) ? 1.0f : 0.0f) +
          (each.premultiplied ? 2.0f : 0.0f);
      wanted.pictures[pictures++] = {each.texture, each.sampler, each.version};
    }
    wanted.effectors.push_back(entry);
  }
  u.how[3] = static_cast<uint32_t>(wanted.effectors.size());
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
    const size_t bytes = d.numbers.size() * sizeof(uint32_t);
    if (numbered &&
        (!ensureStorage(*device, d.numbered, bytes) ||
         !d.numbered->update(PhByteArray(
             reinterpret_cast<const uint8_t *>(d.numbers.data()), bytes))))
      return false;
    d.uploaded = true;
  }
  const auto &entries = wanted.effectors;
  // Something has to be there, though without effectors it is not read. Not one
  // of the others: a buffer bound twice is told twice what it is to be.
  const size_t bytes =
      std::max<size_t>(entries.size(), 1) * sizeof(EffectorEntry) +
      wanted.levels.size() * sizeof(float);
  if (!ensureStorage(*device, d.effectors, bytes) ||
      !ensureStorage(*device, d.numbered, sizeof(uint32_t)))
    return false;
  if (!entries.empty()) {
    PhByteArray told(bytes);
    const size_t before = entries.size() * sizeof(EffectorEntry);
    std::memcpy(told.data(), entries.data(), before);
    if (!wanted.levels.empty())
      std::memcpy(told.data() + before, wanted.levels.data(), bytes - before);
    if (!d.effectors->update(told))
      return false;
  }
  const Program program = source.kind == Source::Kind::Mesh     ? PlaceOnMesh
                          : source.kind == Source::Kind::Points ? PlaceOnPoints
                          : source.kind == Source::Kind::Particles
                              ? PlaceOnParticles
                              : PlaceAsTheyAre;
  PhGpuComputePipeline *pipeline = pipelineOf(*device, program);
  if (!pipeline || !ensureStorage(*device, d.placed,
                                  uint64_t(count) * PhMeshPlacements::Stride))
    return false;
  const auto [blank, blankSampler] = blankPicture(*device);
  if (!blank)
    return false;
  const auto commands = device->acquireCommandBuffer();
  PhGpuBuffer *const written[] = {d.placed.get()};
  if (!commands || !commands->beginComputePass(written, true))
    return false;
  std::vector<PhGpuBuffer *> read{d.given.get()};
  if (program == PlaceOnMesh)
    read.insert(read.end(), {source.vertices, source.triangles});
  else if (program == PlaceOnPoints)
    read.push_back(source.points);
  else if (program == PlaceOnParticles)
    read.push_back(source.particles);
  read.push_back(d.effectors.get());
  read.push_back(d.numbered.get());
  commands->bindComputePipeline(*pipeline);
  for (uint32_t i = 0; i < MaxPictures; ++i) {
    const auto &picture = wanted.pictures[i];
    commands->bindComputeSampler(i, picture.texture ? *picture.texture : *blank,
                                 picture.texture ? *picture.sampler
                                                 : *blankSampler);
  }
  commands->bindComputeStorageBuffers(0, read);
  commands->pushComputeUniformData(0, bytesOf(u));
  commands->dispatch((count + kThreads - 1) / kThreads);
  commands->endComputePass();
  if (!commands->submit(false))
    return false;
  d.count = count;
  d.placedFor = std::move(wanted);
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
  _impl->numbered.reset();
  _impl->effectors.reset();
  _impl->placed.reset();
  _impl->order.reset();
  _impl->uploaded = false;
  _impl->placedFor.reset();
  _impl->sortedFor.reset();
}
