#include "render/PhSmokeRecord.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhSideBySide.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <tuple>
#include <utility>

namespace {

constexpr uint32_t kBlock = 8; // cells a side, as volume_unpack.comp.hlsl
constexpr uint32_t kBlockCells = kBlock * kBlock * kBlock;
constexpr uint32_t kBlockHead = 5;
constexpr uint32_t kThreads = 4;
// Less than that is nothing: a metre of it hides a few thousandths.
constexpr float kLeast = 5e-4f;
constexpr uint32_t kVersion = 1;
// Cells along a side, and the one more of a flow: what is read from a file may
// be finer than what is worked out.
constexpr uint32_t kMostCells = PhSmokeRecord::MaxCells + 1;

// Of a record, in words.
struct Head {
  uint32_t version = kVersion;
  uint32_t smoke[3] = {};
  uint32_t flow[3] = {}; // cells, of which the texture has one more
  uint32_t ratio = 1;
  float flowCell = 0.0f;
  float up[3] = {};
  float seconds = 0.0f;
  uint32_t smokeTable = 0;
  uint32_t flowTable = 0;
  uint32_t words = 0; // of all of it
};
static_assert(sizeof(Head) == 64);
constexpr uint32_t kHeadWords = sizeof(Head) / 4;

using Size = std::array<uint32_t, 3>;

Size blocksOf(const Size &cells) {
  return {(cells[0] + kBlock - 1) / kBlock, (cells[1] + kBlock - 1) / kBlock,
          (cells[2] + kBlock - 1) / kBlock};
}
uint32_t countOf(const Size &size) { return size[0] * size[1] * size[2]; }
Size grown(const Size &size) { return {size[0] + 1, size[1] + 1, size[2] + 1}; }

// A half that is not a number, or below 0, counts for nothing.
uint16_t positive(uint16_t half) {
  return (half & 0x8000u) != 0 || (half & 0x7c00u) == 0x7c00u ? 0 : half;
}

// By its root: beside what is thick, what is thin still shows, and is as far
// off as an eye takes for the same.
uint8_t part(float value, float most) {
  return most > 0.0f
             ? static_cast<uint8_t>(std::lround(
                   std::sqrt(std::clamp(value / most, 0.0f, 1.0f)) * 255.0f))
             : 0;
}

using Block = PhSmokeRecord::Block;
static_assert(std::tuple_size_v<Block> == kBlockCells);

// What of `halves` is in a block, as far as it goes.
bool fillBlock(const std::vector<uint16_t> &halves, const Size &size,
               const Size &block, Block &cells) {
  const Size from = {block[0] * kBlock, block[1] * kBlock, block[2] * kBlock};
  const Size count = {std::min(kBlock, size[0] - from[0]),
                      std::min(kBlock, size[1] - from[1]),
                      std::min(kBlock, size[2] - from[2])};
  for (uint32_t z = 0; z < count[2]; ++z)
    for (uint32_t y = 0; y < count[1]; ++y) {
      const uint16_t *cell =
          halves.data() +
          (((size_t(from[2]) + z) * size[1] + from[1] + y) * size[0] +
           from[0]) *
              4;
      for (uint32_t x = 0; x < count[0]; ++x, cell += 4)
        for (int i = 0; i < 4; ++i)
          cells[x + kBlock * (y + kBlock * z)][i] =
              phHalfToFloat(positive(cell[i]));
    }
  return true;
}

// The words of one block; none when there is nothing in it.
std::vector<uint32_t> packBlock(const Block &cells, bool isWarmthAlone) {
  std::array<float, 4> most{}, sum{};
  for (const auto &cell : cells)
    for (int i = isWarmthAlone ? 3 : 0; i < 4; ++i) {
      most[i] = std::max(most[i], cell[i]);
      sum[i] += cell[i];
    }
  if (!(most[3] >= kLeast))
    return {};

  // Nearly always it is all of one colour.
  std::array<float, 3> color{};
  for (int i = 0; i < 3; ++i)
    color[i] = sum[i] / sum[3];
  bool isColored = false;
  if (!isWarmthAlone)
    for (const auto &cell : cells)
      for (int i = 0; i < 3; ++i)
        isColored = isColored || std::abs(cell[i] - color[i] * cell[3]) >
                                     std::max(most[i], most[3]) / 200.0f;

  std::vector<uint32_t> words(kBlockHead +
                              (isColored ? kBlockCells : kBlockCells / 4));
  words[0] = isColored ? 1 : 0;
  for (int i = 0; i < 3; ++i)
    words[1 + i] = std::bit_cast<uint32_t>(isColored ? most[i] : color[i]);
  words[4] = std::bit_cast<uint32_t>(most[3]);
  for (uint32_t at = 0; at < kBlockCells; ++at) {
    if (!isColored) {
      words[kBlockHead + at / 4] |= uint32_t(part(cells[at][3], most[3]))
                                    << (at % 4 * 8);
      continue;
    }
    for (int i = 0; i < 4; ++i)
      words[kBlockHead + at] |= uint32_t(part(cells[at][i], most[i]))
                                << (i * 8);
  }
  return words;
}

// The same back again, as volume_unpack.comp.hlsl has it. False when there is
// nothing in it. Of a record that headOf found to be one.
bool unpackBlock(std::span<const uint8_t> record, uint32_t table,
                 const Size &blocks, const Size &block, Block &cells) {
  if (block[0] >= blocks[0] || block[1] >= blocks[1] || block[2] >= blocks[2])
    return false;
  const auto wordAt = [&](size_t word) {
    uint32_t value = 0;
    std::memcpy(&value, record.data() + word * 4, 4);
    return value;
  };
  const size_t at = wordAt(
      table + (size_t(block[2]) * blocks[1] + block[1]) * blocks[0] + block[0]);
  if (at == 0)
    return false;
  const bool isColored = wordAt(at) != 0;
  std::array<float, 4> most{};
  for (size_t i = 0; i < 4; ++i)
    most[i] = std::bit_cast<float>(wordAt(at + 1 + i));
  const uint8_t *parts = record.data() + (at + kBlockHead) * 4;
  const auto much = [](uint8_t part) {
    const float root = float(part) / 255.0f;
    return root * root;
  };
  for (size_t cell = 0; cell < kBlockCells; ++cell) {
    if (isColored) {
      for (size_t i = 0; i < 4; ++i)
        cells[cell][i] = most[i] * much(parts[cell * 4 + i]);
    } else {
      const float amount = most[3] * much(parts[cell]);
      cells[cell] = {most[0] * amount, most[1] * amount, most[2] * amount,
                     amount};
    }
  }
  return true;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

std::vector<uint16_t> download(PhGpuDevice &device, PhGpuTexture &texture) {
  std::vector<uint16_t> halves(size_t(texture.width()) * texture.height() *
                               texture.depthOrLayers() * 4);
  auto commands = device.acquireCommandBuffer();
  if (!commands || !texture.download(*commands, halves.data()))
    halves.clear();
  return halves;
}

// Whether a record is what it says, so that nothing is read past its end.
std::optional<Head> headOf(std::span<const uint8_t> record) {
  Head head;
  if (record.size() < sizeof(Head) || record.size() % 4 != 0)
    return std::nullopt;
  std::memcpy(&head, record.data(), sizeof(Head));
  const uint64_t words = record.size() / 4;
  if (head.version != kVersion || head.words != words ||
      !std::isfinite(head.flowCell) || !(head.flowCell > 0.0f) ||
      head.ratio < 1)
    return std::nullopt;
  for (int i = 0; i < 3; ++i)
    if (head.smoke[i] < 1 || head.smoke[i] > kMostCells || head.flow[i] < 1 ||
        head.flow[i] >= kMostCells || !std::isfinite(head.up[i]))
      return std::nullopt;
  const auto isIn = [&](uint32_t table, const Size &cells) {
    const uint64_t count = countOf(blocksOf(cells));
    if (table < kHeadWords || table + count > words)
      return false;
    for (uint64_t i = 0; i < count; ++i) {
      uint32_t at = 0, isColored = 0;
      std::memcpy(&at, record.data() + (table + i) * 4, 4);
      if (at == 0)
        continue;
      if (uint64_t(at) + kBlockHead > words)
        return false;
      std::memcpy(&isColored, record.data() + size_t(at) * 4, 4);
      if (uint64_t(at) + kBlockHead +
              (isColored ? kBlockCells : kBlockCells / 4) >
          words)
        return false;
    }
    return true;
  };
  const Size smoke = {head.smoke[0], head.smoke[1], head.smoke[2]};
  const Size flow = {head.flow[0], head.flow[1], head.flow[2]};
  if (!isIn(head.smokeTable, smoke) || !isIn(head.flowTable, grown(flow)))
    return std::nullopt;
  return head;
}

} // namespace

std::optional<PhSmokeRecord> PhSmokeRecord::take(const PhVolumeSolver &solver,
                                                 double seconds) {
  PhGpuTexture *const smoke = solver.smoke();
  PhGpuTexture *const flow = solver.flow();
  PhGpuDevice *const device = gpuDevice();
  if (!smoke || !flow || !device)
    return std::nullopt;
  PhSmokeRecord record;
  record.grid = solver.grid();
  record.up = solver.settings().up;
  record.seconds = static_cast<float>(seconds);
  record.smoke = download(*device, *smoke);
  record.flow = download(*device, *flow);
  if (record.smoke.empty() || record.flow.empty())
    return std::nullopt;
  return record;
}

PhSmokeRecord::Cells PhSmokeRecord::cells() const {
  const auto from = [](const std::vector<uint16_t> &halves,
                       const Size &size) -> Filling {
    if (halves.size() != size_t(countOf(size)) * 4)
      return [](const Size &, Block &) { return false; };
    return [&halves, size](const Size &block, Block &cells) {
      return fillBlock(halves, size, block, cells);
    };
  };
  return {grid, from(smoke, grid.smoke), from(flow, grown(grid.flow))};
}

std::optional<PhSmokeRecord::Cells>
PhSmokeRecord::cellsOf(std::span<const uint8_t> packed) {
  const auto head = headOf(packed);
  if (!head)
    return std::nullopt;
  Cells found;
  std::ranges::copy(head->smoke, found.grid.smoke.begin());
  std::ranges::copy(head->flow, found.grid.flow.begin());
  found.grid.ratio = head->ratio;
  found.grid.flowCell = head->flowCell;
  const auto from = [packed](uint32_t table, const Size &size) -> Filling {
    return [packed, table, blocks = blocksOf(size)](const Size &block,
                                                    Block &cells) {
      return unpackBlock(packed, table, blocks, block, cells);
    };
  };
  found.smoke = from(head->smokeTable, found.grid.smoke);
  found.warmth = from(head->flowTable, grown(found.grid.flow));
  return found;
}

std::vector<uint8_t> PhSmokeRecord::pack() const {
  const Cells all = cells();
  return packOf(all.smoke, all.warmth);
}

std::vector<uint8_t> PhSmokeRecord::packOf(const Filling &smokeIn,
                                           const Filling &warmthIn) const {
  Head head;
  std::ranges::copy(grid.smoke, head.smoke);
  std::ranges::copy(grid.flow, head.flow);
  head.ratio = grid.ratio;
  head.flowCell = grid.flowCell;
  for (int i = 0; i < 3; ++i)
    head.up[i] = up[i];
  head.seconds = seconds;

  std::vector<uint32_t> words(kHeadWords);
  const auto add = [&](const Filling &fill, const Size &size,
                       bool isWarmthAlone) {
    const auto table = static_cast<uint32_t>(words.size());
    const Size blocks = blocksOf(size);
    std::vector<std::vector<uint32_t>> packed(countOf(blocks));
    phSideBySide(blocks[2], [&](size_t z) {
      for (uint32_t y = 0; y < blocks[1]; ++y)
        for (uint32_t x = 0; x < blocks[0]; ++x) {
          Block cells{};
          if (fill({x, y, static_cast<uint32_t>(z)}, cells))
            packed[(z * blocks[1] + y) * blocks[0] + x] =
                packBlock(cells, isWarmthAlone);
        }
    });
    words.resize(words.size() + packed.size());
    for (size_t i = 0; i < packed.size(); ++i) {
      if (packed[i].empty())
        continue;
      words[table + i] = static_cast<uint32_t>(words.size());
      words.insert(words.end(), packed[i].begin(), packed[i].end());
    }
    return table;
  };
  head.smokeTable = add(smokeIn, grid.smoke, false);
  head.flowTable = add(warmthIn, grown(grid.flow), true);
  head.words = static_cast<uint32_t>(words.size());
  std::memcpy(words.data(), &head, sizeof(Head));
  std::vector<uint8_t> bytes(words.size() * 4);
  std::memcpy(bytes.data(), words.data(), bytes.size());
  return bytes;
}

// ── Shown again ──────────────────────────────────────────────────────────────

namespace {

struct UnpackUniform {
  uint32_t size[3];
  uint32_t table;
};
// volume_gaps.comp.hlsl's.
struct GapsUniform {
  uint32_t smokeCells[3];
  uint32_t smokeTable;
  uint32_t flowSize[3];
  uint32_t flowTable;
  uint32_t ratio;
  uint32_t unused[3];
};

struct PipelineCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuComputePipeline> unpack, gaps;
  PhGpuServer *teardownServer = nullptr;
};
PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

// Null unless all are there.
PipelineCache *pipelines(PhGpuDevice &device) {
  PipelineCache &cache = pipelineCache();
  const std::lock_guard lock(cache.mutex);
  if (cache.gaps)
    return &cache;
  auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      const std::lock_guard lock(dropped.mutex);
      dropped.unpack.reset();
      dropped.gaps.reset();
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/volume_unpack.comp.spv";
  desc.readOnlyStorageBuffers = 1;
  desc.readWriteStorageTextures = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = desc.threadsY = desc.threadsZ = kThreads;
  cache.unpack = device.newComputePipeline();
  if (!cache.unpack->create(desc))
    return nullptr;
  desc.path = "exe://shader/volume_gaps_record.comp.spv";
  auto gaps = device.newComputePipeline();
  if (!gaps->create(desc))
    return nullptr;
  cache.gaps = std::move(gaps);
  return &cache;
}

} // namespace

struct PhRecordedSmoke::Impl {
  std::unique_ptr<PhGpuTexture> smoke, flow, gaps;
  std::unique_ptr<PhGpuBuffer> buffer;
  PhVolumeSolver::Grid grid;
  PhVector3f up{0.0f, 1.0f, 0.0f};
  float seconds = 0.0f;
  bool isThere = false;

  static bool ensure(PhGpuDevice &device, std::unique_ptr<PhGpuTexture> &held,
                     const Size &size) {
    if (held && held->width() == size[0] && held->height() == size[1] &&
        held->depthOrLayers() == size[2])
      return true;
    auto texture = device.newTexture();
    texture->setType(PhGpuTextureType::Texture3D);
    texture->setFormat(PhGpuTextureFormat::RGBA16F);
    texture->setSize(size[0], size[1], size[2]);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ComputeStorageWrite);
    if (!texture->create())
      return false;
    held = std::move(texture);
    return true;
  }

  // Runs over all of `into`.
  bool run(PhGpuCommandBuffer &commands, PhGpuComputePipeline &pipeline,
           PhGpuTexture &into, const PhByteArray &uniform) const {
    const PhGpuStorageTextureTarget written[] = {{&into}};
    if (!commands.beginComputePass(written, {}, true))
      return false;
    commands.bindComputePipeline(pipeline);
    PhGpuBuffer *const read[] = {buffer.get()};
    commands.bindComputeStorageBuffers(0, read);
    commands.pushComputeUniformData(0, uniform);
    const auto groups = [](uint32_t count) {
      return (count + kThreads - 1) / kThreads;
    };
    commands.dispatch(groups(into.width()), groups(into.height()),
                      groups(into.depthOrLayers()));
    commands.endComputePass();
    return true;
  }
};

PhRecordedSmoke::PhRecordedSmoke() : _impl(std::make_unique<Impl>()) {}
PhRecordedSmoke::~PhRecordedSmoke() = default;

bool PhRecordedSmoke::show(std::span<const uint8_t> record,
                           PhGpuCommandBuffer *given) {
  Impl &d = *_impl;
  d.isThere = false;
  const auto head = headOf(record);
  PhGpuDevice *const device = gpuDevice();
  const PipelineCache *const made =
      head && device ? pipelines(*device) : nullptr;
  if (!made)
    return false;
  const Size smoke = {head->smoke[0], head->smoke[1], head->smoke[2]};
  const Size cells = {head->flow[0], head->flow[1], head->flow[2]};
  const Size flow = grown(cells);
  if (!Impl::ensure(*device, d.smoke, smoke) ||
      !Impl::ensure(*device, d.flow, flow) ||
      !Impl::ensure(*device, d.gaps, blocksOf(smoke)))
    return false;
  if (!d.buffer || d.buffer->size() < record.size()) {
    auto buffer = device->newBuffer();
    buffer->setType(PhGpuBufferType::Storage);
    // The last one may still be read.
    buffer->setUsage(PhGpuBufferUsage::Stream);
    buffer->setSize(std::bit_ceil(static_cast<uint32_t>(record.size())));
    if (!buffer->create())
      return false;
    d.buffer = std::move(buffer);
  }
  if (!d.buffer->update(PhByteArray(record.data(), record.size())))
    return false;
  std::unique_ptr<PhGpuCommandBuffer> own;
  if (!given)
    own = device->acquireCommandBuffer();
  PhGpuCommandBuffer *const commands = given ? given : own.get();
  const auto bytesOf = [](const auto &uniform) {
    return PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                       sizeof(uniform));
  };
  const UnpackUniform ofSmoke{{smoke[0], smoke[1], smoke[2]}, head->smokeTable};
  const UnpackUniform ofFlow{{flow[0], flow[1], flow[2]}, head->flowTable};
  const GapsUniform ofGaps{{smoke[0], smoke[1], smoke[2]}, head->smokeTable,
                           {flow[0], flow[1], flow[2]},    head->flowTable,
                           std::max(head->ratio, 1u),      {}};
  if (!commands ||
      !d.run(*commands, *made->unpack, *d.smoke, bytesOf(ofSmoke)) ||
      !d.run(*commands, *made->unpack, *d.flow, bytesOf(ofFlow)) ||
      !d.run(*commands, *made->gaps, *d.gaps, bytesOf(ofGaps)) ||
      (own && !own->submit(false)))
    return false;
  d.grid.smoke = smoke;
  d.grid.flow = cells;
  d.grid.ratio = head->ratio;
  d.grid.flowCell = head->flowCell;
  d.up = {head->up[0], head->up[1], head->up[2]};
  d.seconds = head->seconds;
  d.isThere = true;
  return true;
}

PhGpuTexture *PhRecordedSmoke::smoke() const {
  return _impl->isThere ? _impl->smoke.get() : nullptr;
}
PhGpuTexture *PhRecordedSmoke::flow() const {
  return _impl->isThere ? _impl->flow.get() : nullptr;
}
PhGpuTexture *PhRecordedSmoke::gaps() const {
  return _impl->isThere ? _impl->gaps.get() : nullptr;
}
uint32_t PhRecordedSmoke::gapBlock() const { return kBlock; }
const PhVolumeSolver::Grid &PhRecordedSmoke::grid() const {
  return _impl->grid;
}
const PhVector3f &PhRecordedSmoke::up() const { return _impl->up; }
float PhRecordedSmoke::seconds() const { return _impl->seconds; }
void PhRecordedSmoke::release() { _impl = std::make_unique<Impl>(); }
