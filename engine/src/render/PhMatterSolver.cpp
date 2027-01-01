#include "render/PhMatterSolver.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <mutex>
#include <numbers>
#include <span>
#include <string>

namespace {

constexpr uint32_t kThreads = 64;
constexpr uint32_t kMatterBytes = 80;
// A node is 16 bytes, and a block 64 of them.
constexpr uint32_t kBlockBytes = 1024;
constexpr uint32_t kLeastEntries = 1024;
// ⚠️ No more groups than these go in one dispatch everywhere.
constexpr uint32_t kMostEntries = 65536;
constexpr uint32_t kWipeRow = 1024;

// From node to node, in spacings: 8 particles lie in a cube of them.
constexpr float kNode = 2.0f;
// How far what one does to another may go in a part, from node to node: faster
// it blows up.
constexpr float kSoundInPart = 0.5f;
// What lies nearer to a surface than this holds a node there, from node to
// node: with none below what rests on it, it would be drawn into it.
constexpr float kHeld = 0.5f;
// Jelly comes to rest as if each part of it moved on so many seconds behind
// what pulls it.
constexpr float kRest = 0.01f;
constexpr int kLeastParts = 4;
constexpr int kMostParts = 32;

enum Stage : size_t { Claim, Give, Nodes, Take, Clear, Wipe, StageCount };

struct StageInfo {
  const char *name;
  uint32_t read;
  uint32_t written;
  // ⚠️ Nothing where it has no use for them: what comes after them is counted
  // from those the shader was left with.
  uint32_t uniforms = 1;
};
constexpr std::array<StageInfo, StageCount> kStages{{
    {"claim", 0, 5},
    {"give", 4, 2},
    {"grid", 4, 1},
    {"take", 5, 7},
    {"clear", 1, 2, 0},
    {"wipe", 0, 2, 0},
}};

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, StageCount> stages;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

bool preparePipelines(PhGpuDevice &device) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.stages = {};
      dropped.teardownServer = nullptr;
    });
  }
  for (size_t i = 0; i < StageCount; ++i) {
    if (cache.stages[i])
      continue;
    PhGpuComputePipeline::Desc desc;
    desc.path = std::string("exe://shader/particle_matter_") + kStages[i].name +
                ".comp.spv";
    desc.readOnlyStorageBuffers = kStages[i].read;
    desc.readWriteStorageBuffers = kStages[i].written;
    desc.uniformBuffers = kStages[i].uniforms;
    desc.threadsX = kThreads;
    auto made = device.newComputePipeline();
    if (!made->create(desc))
      return false;
    cache.stages[i] = std::move(made);
  }
  return true;
}

std::unique_ptr<PhGpuBuffer> storageOf(PhGpuDevice &device, uint32_t bytes) {
  auto made = device.newBuffer();
  made->setType(PhGpuBufferType::Storage);
  made->setSize(bytes);
  return made->create() ? std::move(made) : nullptr;
}

// The two moduli of one that is as stiff as `square`, a speed squared, when it
// is pressed without room to give way, and gives way to its sides by `poisson`.
struct Moduli {
  float lambda;
  float mu;
};
Moduli moduliOf(float square, float poisson) {
  const float mu = square * (1.0f - 2.0f * poisson) / (2.0f - 2.0f * poisson);
  return {square - 2.0f * mu, mu};
}

} // namespace

PhMatterSolver::PhMatterSolver() = default;
PhMatterSolver::~PhMatterSolver() = default;

PhMatterSolver::Step PhMatterSolver::stepOf(const PhParticleSettings &s,
                                            double seconds, float metres,
                                            const Eigen::Vector3f &about) {
  const float node = kNode * std::max(s.liquidSpacing, 1e-6f);
  const float perMetre = 1.0f / std::max(metres, 1e-6f);
  const float firm = std::max(s.firmness, 1e-3f);

  // How fast what one does to another goes through it, in metres a second:
  // from what it is to bear. A cubic metre of it is a tonne, so a kilopascal is
  // a metre a second, squared.
  float fast = 10.0f, poisson = 0.3f;
  switch (s.matter) {
  case PhParticleMatter::Snow:
    fast = std::sqrt(firm * 20.0f);
    poisson = 0.2f;
    break;
  case PhParticleMatter::Mud:
    fast = std::max(10.0f, std::sqrt(firm * 30.0f));
    poisson = 0.35f;
    break;
  case PhParticleMatter::Jelly:
    fast = std::sqrt(firm * 2.0f);
    poisson = 0.4f;
    break;
  default:
    break;
  }
  fast *= perMetre;

  // Snow that is pressed grows harder, if the parts are short enough for it.
  const float fastest = s.matter == PhParticleMatter::Snow
                            ? std::max(1.5f * fast, 10.0f * perMetre)
                            : fast;

  Step step;
  Uniform &u = step.uniform;
  const auto whole = static_cast<float>(seconds);
  step.parts = std::clamp(
      static_cast<int>(std::ceil(whole * fastest / (kSoundInPart * node))),
      kLeastParts, kMostParts);
  const float part = whole / float(step.parts);
  const float most = kSoundInPart * node / part;
  fast = std::min(fast, most);

  u.sizes[1] = static_cast<uint32_t>(s.matter);
  u.lengths[0] = node;
  u.lengths[1] = part;
  u.lengths[2] = whole;
  u.lengths[3] = kNode * kNode * kNode;
  u.timing[1] = float(step.parts);
  u.timing[3] = kHeld * node * std::max(metres, 1e-6f);
  const Moduli moduli = moduliOf(fast * fast, poisson);
  u.strength[0] = moduli.lambda;
  u.strength[1] = moduli.mu;
  u.strength[2] = std::clamp(most * most / (fast * fast), 1.0f, 10.0f);
  u.strength[3] =
      std::sqrt(2.0f / 3.0f) * firm * perMetre * perMetre; // von Mises
  if (s.matter == PhParticleMatter::Jelly)
    u.strength[3] = moduli.mu * std::min(kRest, 4.0f * part);
  if (s.matter == PhParticleMatter::Sand) {
    const float angle = std::clamp(s.reposeAngle, 0.0f, 60.0f) *
                        std::numbers::pi_v<float> / 180.0f;
    u.giving[0] = std::sqrt(2.0f / 3.0f) * 2.0f * std::sin(angle) /
                  (3.0f - std::sin(angle));
    u.giving[1] = 0.03f * std::clamp(s.clumping, 0.0f, 1.0f);
  } else if (s.matter == PhParticleMatter::Snow) {
    u.giving[1] = 0.0075f;
    u.giving[2] = 0.025f;
    u.giving[3] = 10.0f;
  }
  for (int i = 0; i < 3; ++i)
    u.about[i] = static_cast<int32_t>(
        std::clamp(std::floor(about[i] / (4.0f * node)), -1e8f, 1e8f));
  return step;
}

bool PhMatterSolver::prepare(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                             uint32_t slots) {
  const uint32_t entries =
      std::clamp(std::bit_ceil(slots / 8), kLeastEntries, kMostEntries);
  const uint32_t own = slots * kMatterBytes;
  if (!_matter || _matter->size() != own)
    _matter = storageOf(device, own);
  if (!_matter)
    return false;
  if (_isClean && _entries == entries)
    return true;
  _isClean = false;
  for (int i = 0; i < 2; ++i) {
    _nodes[i] = storageOf(device, entries * kBlockBytes);
    _tables[i] = storageOf(device, entries * 4);
    _lists[i] = storageOf(device, entries * 4);
    if (!_nodes[i] || !_tables[i] || !_lists[i])
      return false;
  }
  for (auto &count : _counts) {
    count = device.newBuffer();
    count->setType(PhGpuBufferType::Arguments);
    count->setSize(12);
    const std::array<uint32_t, 3> none{0, 1, 1};
    if (!count->create() ||
        !count->update(PhByteArray(
            reinterpret_cast<const uint8_t *>(none.data()), sizeof(none))))
      return false;
  }
  for (int i = 0; i < 2; ++i) {
    PhGpuBuffer *const written[] = {_nodes[i].get(), _tables[i].get()};
    if (!commands.beginComputePass(written, true))
      return false;
    commands.bindComputePipeline(*pipelineCache().stages[Wipe]);
    commands.dispatch(kWipeRow, entries / kWipeRow);
    commands.endComputePass();
  }
  _entries = entries;
  _isClean = true;
  return true;
}

bool PhMatterSolver::run(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                         const Step &step, const Buffers &with) {
  Uniform u = step.uniform;
  if (!preparePipelines(device) || !prepare(device, commands, u.range[1]))
    return false;
  // Until all of it is recorded, for what is left of a part not to be taken
  // for a grid nobody has used.
  _isClean = false;
  u.sizes[0] = _entries - 1;
  const uint32_t groups = (u.range[2] + kThreads - 1) / kThreads;

  const auto pass = [&](Stage stage, std::initializer_list<PhGpuBuffer *> read,
                        std::initializer_list<PhGpuBuffer *> written,
                        PhGpuBuffer *counted = nullptr) {
    if (!commands.beginComputePass(std::span(written.begin(), written.size()),
                                   true))
      return false;
    commands.bindComputePipeline(*pipelineCache().stages[stage]);
    if (read.size() > 0)
      commands.bindComputeStorageBuffers(0,
                                         std::span(read.begin(), read.size()));
    if (kStages[stage].uniforms > 0)
      commands.pushComputeUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&u), sizeof(u)));
    if (counted)
      commands.dispatchIndirect(*counted);
    else
      commands.dispatch(groups);
    commands.endComputePass();
    return true;
  };

  PhGpuBuffer *const matter = _matter.get();
  if (!pass(Claim, {},
            {with.particles, matter, _tables[_part % 2].get(),
             _lists[_part % 2].get(), _counts[_part % 3].get()}))
    return false;
  for (int i = 0; i < step.parts; ++i, ++_part) {
    PhGpuBuffer *const nodes = _nodes[_part % 2].get();
    PhGpuBuffer *const table = _tables[_part % 2].get();
    PhGpuBuffer *const list = _lists[_part % 2].get();
    PhGpuBuffer *const nextNodes = _nodes[(_part + 1) % 2].get();
    PhGpuBuffer *const nextTable = _tables[(_part + 1) % 2].get();
    PhGpuBuffer *const nextList = _lists[(_part + 1) % 2].get();
    PhGpuBuffer *const count = _counts[_part % 3].get();
    PhGpuBuffer *const nextCount = _counts[(_part + 1) % 3].get();
    // Of the part before, and after the next.
    PhGpuBuffer *const otherCount = _counts[(_part + 2) % 3].get();
    u.timing[0] = (float(i) + 0.5f) / float(step.parts);
    u.timing[2] = i + 1 == step.parts ? 1.0f : 0.0f;
    u.meeting[0] = step.from + step.pace * u.lengths[1] * float(i + 1);
    u.meeting[1] = step.pace;
    if (!pass(Clear, {nextList}, {nextNodes, nextTable}, otherCount) ||
        !pass(Give, {table, with.particles, matter, with.order},
              {nodes, otherCount}) ||
        !pass(Nodes, {table, list, with.colliders, with.fields}, {nodes},
              count) ||
        !pass(Take, {table, nodes, with.colliders, with.fields, with.overLife},
              {with.particles, matter, with.trails, nextTable, nextList,
               nextCount, with.notes}))
      return false;
  }
  _isClean = true;
  return true;
}
