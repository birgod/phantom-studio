#include "render/PhLiquidSurface.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhPointGrid.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <utility>

namespace {

constexpr uint32_t kThreads = 64;
// The grid's, as in liquid_surface.comp.hlsl.
constexpr uint32_t kBlocks = 256;
constexpr uint32_t kMarkWords = kBlocks * kBlocks * kBlocks / 32;
constexpr uint32_t kCorners = 64; // of a block
constexpr float kBlockCells = 4.0f;
// Of tally.comp.hlsl.
constexpr uint32_t kTallyWords = 512;
constexpr uint32_t kTallyGroups = 1024;
static_assert(kMarkWords <= kTallyWords * kTallyGroups);
// A dispatch has no more groups than that.
constexpr uint32_t kMostRoom = 65535;
constexpr uint32_t kLeastRoom = 4096;
constexpr uint32_t kMostFaces = 1048576;
constexpr uint32_t kLeastFaces = 16384;
constexpr uint32_t kArgumentBytes = 24;
constexpr uint32_t kFaceBytes = 6 * sizeof(uint32_t);

// In spacings: how far a particle is felt, and how far the surface is from one
// that is alone: a drop then holds what a particle stands for, and still water
// is half a spacing above the uppermost, or a tenth more. No part
// of it is further than kFurthest from the nearest.
constexpr float kReach = 1.75f;
constexpr float kRadius = 0.6f;
constexpr float kFurthest = 1.1f;

struct Uniform {
  float grid[4]{};
  float shape[4]{};
  uint32_t counts[4]{};
  uint32_t finding[4]{};
};
static_assert(sizeof(Uniform) == 64);

enum Stage : size_t {
  Clear,
  Mark,
  CountBlocks,
  Sum,
  PlaceBlocks,
  Level,
  Smooth,
  CountFaces,
  Tally,
  Place,
  Vertices,
  Faces,
  StageCount
};

struct StageInfo {
  const char *name;
  uint32_t read;
  uint32_t written;
};
constexpr std::array<StageInfo, StageCount> kStages{{
    {"liquid_surface_clear", 0, 3},
    {"liquid_surface_mark", 1, 1},
    {"tally_bits_count", 1, 1},
    {"tally_sum", 0, 2},
    {"tally_bits", 2, 2},
    {"liquid_surface_level", 3, 1},
    {"liquid_surface_smooth", 4, 1},
    {"liquid_surface_count", 4, 3},
    {"tally_count", 1, 1},
    {"tally", 2, 1},
    {"liquid_surface_vertices", 6, 1},
    {"liquid_surface_faces", 8, 1},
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

bool preparePipelines(PhGpuServer &server) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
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
    desc.path = std::string("exe://shader/") + kStages[i].name + ".comp.spv";
    desc.readOnlyStorageBuffers = kStages[i].read;
    desc.readWriteStorageBuffers = kStages[i].written;
    desc.uniformBuffers = 1;
    desc.threadsX = kThreads;
    auto made = server.device()->newComputePipeline();
    if (!made->create(desc))
      return false;
    cache.stages[i] = std::move(made);
  }
  return true;
}

PhGpuServer *gpuServer() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server && server->device() ? server : nullptr;
}

bool ensure(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
            uint32_t bytes, PhGpuBufferType type = PhGpuBufferType::Storage) {
  if (buffer && buffer->size() >= bytes)
    return true;
  auto made = device.newBuffer();
  made->setType(type);
  made->setComputeWritable(type == PhGpuBufferType::Vertex ||
                           type == PhGpuBufferType::Index);
  made->setComputeReadable(type == PhGpuBufferType::Vertex);
  made->setSize(bytes);
  if (!made->create())
    return false;
  buffer = std::move(made);
  return true;
}

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

} // namespace

struct PhLiquidSurface::Impl {
  // Which blocks there are: a bit for each of the grid, how many are before
  // each word of them, and which each is.
  std::unique_ptr<PhGpuBuffer> marks, begins, places;
  std::unique_ptr<PhGpuBuffer> tally;  // where the groups of a tally begin
  std::unique_ptr<PhGpuBuffer> blocks; // a dispatch of a group for each
  PhPointGrid grid;
  std::array<std::unique_ptr<PhGpuBuffer>, 2> levels;
  // How many of each block, and how many before it; which cells have a vertex.
  std::unique_ptr<PhGpuBuffer> faces, faceBegins, met, vertexBegins, cells;
  std::unique_ptr<PhGpuBuffer> vertices, indices;
  std::unique_ptr<PhGpuBuffer> joints;  // how many vertices, the same way
  std::unique_ptr<PhGpuBuffer> drawing; // a draw of all faces
  uint32_t room = 0;
  uint32_t faceRoom = 0;
  // Of small balls, there are a few more of them than of faces.
  uint32_t vertexRoom() const { return faceRoom / 8 * 9; }
  // What isOverflowing() is told by.
  struct Asked {
    uint32_t room = 0;
    bool isAsked = false;
    bool isTooMuch = false;
  };
  Asked askedBlocks, askedVertices, askedFaces;
  bool isMade = false;

  bool prepare(PhGpuDevice &device, uint32_t wanted) {
    const uint32_t blockRoom = std::max(
        room, std::clamp(
                  uint32_t(std::min<uint64_t>(uint64_t(wanted) * 4, kMostRoom)),
                  kLeastRoom, kMostRoom));
    const uint32_t wide =
        std::max(faceRoom, std::clamp(uint32_t(std::min<uint64_t>(
                                          uint64_t(wanted) * 16, kMostFaces)),
                                      kLeastFaces, kMostFaces));
    if (!ensure(device, marks, kMarkWords * 4) ||
        !ensure(device, begins, kMarkWords * 4) ||
        !ensure(device, places, blockRoom * 4) ||
        !ensure(device, tally, kTallyGroups * 4) ||
        !ensure(device, blocks, kArgumentBytes, PhGpuBufferType::Arguments) ||
        !ensure(device, levels[0], blockRoom * kCorners * 4) ||
        !ensure(device, levels[1], blockRoom * kCorners * 4) ||
        // Cleared by 256 bytes at a time.
        !ensure(device, faces, (blockRoom + 63) / 64 * 256) ||
        !ensure(device, met, (blockRoom + 63) / 64 * 256) ||
        !ensure(device, faceBegins, blockRoom * 4) ||
        !ensure(device, vertexBegins, blockRoom * 4) ||
        !ensure(device, cells, blockRoom * 8) ||
        !ensure(device, joints, kArgumentBytes, PhGpuBufferType::Arguments) ||
        !ensure(device, drawing, kArgumentBytes, PhGpuBufferType::Arguments) ||
        !ensure(device, vertices,
                wide / 8 * 9 * uint32_t(sizeof(PhMesh3d::Vertex)),
                PhGpuBufferType::Vertex) ||
        !ensure(device, indices, wide * kFaceBytes, PhGpuBufferType::Index))
      return false;
    room = blockRoom;
    faceRoom = wide;
    return true;
  }

  // How many there were, once the GPU has said.
  static void ask(PhGpuBuffer &arguments, Asked &asked, uint32_t roomNow) {
    std::vector<uint8_t> bytes;
    if (asked.isAsked && arguments.takeRead(bytes)) {
      asked.isAsked = false;
      uint32_t all = 0;
      if (bytes.size() >= kArgumentBytes) {
        std::memcpy(&all, bytes.data() + 20, sizeof(all));
        asked.isTooMuch = all > asked.room;
      }
    }
    if (!asked.isAsked && arguments.startRead(kArgumentBytes)) {
      asked.isAsked = true;
      asked.room = roomNow;
    }
  }
};

PhLiquidSurface::PhLiquidSurface() : _impl(std::make_unique<Impl>()) {}
PhLiquidSurface::~PhLiquidSurface() = default;

bool PhLiquidSurface::make(PhGpuCommandBuffer &commands, const Making &making) {
  Impl &impl = *_impl;
  PhGpuServer *server = gpuServer();
  const bool wasMade = std::exchange(impl.isMade, false);
  if (!server || !making.points || !(making.spacing > 0.0f) ||
      making.count > PhGpuPoints::MostPoints || !preparePipelines(*server) ||
      !impl.prepare(*server->device(), std::max(making.room, making.count)))
    return false;
  // Of the moment before, which is on its way by now.
  if (wasMade) {
    Impl::ask(*impl.blocks, impl.askedBlocks, impl.room);
    Impl::ask(*impl.joints, impl.askedVertices, impl.vertexRoom());
    Impl::ask(*impl.drawing, impl.askedFaces, impl.faceRoom);
  }

  PhPointGrid::Source source;
  source.buffer = making.points;
  source.count = making.count;
  const float reach = making.spacing * kReach;
  if (!impl.grid.build(commands, source, reach, making.room))
    return false;

  const float detail = std::clamp(making.detail, LeastDetail, MostDetail);
  const float cell = making.spacing * detail;
  Uniform u;
  // On the corners of blocks, for a surface at rest not to change as what the
  // grid is about moves.
  for (int i = 0; i < 3; ++i)
    u.grid[i] =
        std::round(making.about[i] / (cell * kBlockCells)) * cell * kBlockCells;
  u.grid[3] = cell;
  u.shape[0] = kReach / detail;
  u.shape[1] = kRadius / detail;
  u.shape[3] = kFurthest / detail;
  u.counts[0] = making.count;
  u.counts[1] = impl.vertexRoom();
  u.counts[2] = impl.room;
  u.counts[3] = impl.faceRoom;
  u.finding[0] = impl.grid.placeMask();
  u.finding[1] = std::bit_cast<uint32_t>(reach);

  const auto run = [&](Stage stage, std::initializer_list<PhGpuBuffer *> read,
                       std::initializer_list<PhGpuBuffer *> written,
                       const auto &uniform, uint32_t groups) {
    // In place, though the last mesh may still be drawn: that comes before in
    // the queue.
    if (!commands.beginComputePass(std::span(written.begin(), written.size()),
                                   true))
      return false;
    commands.bindComputePipeline(*pipelineCache().stages[stage]);
    if (read.size() > 0)
      commands.bindComputeStorageBuffers(0,
                                         std::span(read.begin(), read.size()));
    commands.pushComputeUniformData(0, bytesOf(uniform));
    if (groups > 0)
      commands.dispatch(groups);
    else
      commands.dispatchIndirect(*impl.blocks);
    commands.endComputePass();
    return true;
  };
  const auto groupsOf = [](uint32_t count, uint32_t each) {
    return std::max((count + each - 1) / each, 1u);
  };
  constexpr uint32_t kEachBlock = 0; // a group, as `blocks` says

  using Four = std::array<uint32_t, 4>;
  PhGpuBuffer *const marks = impl.marks.get(), *const begins =
                                                   impl.begins.get();
  PhGpuBuffer *const places = impl.places.get(), *const tally =
                                                     impl.tally.get();
  const uint32_t markGroups = groupsOf(kMarkWords, kTallyWords);
  const Four blockTally{kMarkWords, markGroups, impl.room, 0};
  bool ok = run(Clear, {}, {marks, impl.faces.get(), impl.met.get()}, u,
                groupsOf(kMarkWords, kThreads * 16)) &&
            run(Mark, {making.points}, {marks}, u,
                groupsOf(making.count, kThreads)) &&
            run(CountBlocks, {marks}, {tally}, blockTally, markGroups) &&
            run(Sum, {}, {tally, impl.blocks.get()}, blockTally, 1) &&
            run(PlaceBlocks, {marks, tally}, {begins, places}, blockTally,
                markGroups) &&
            run(Level, {impl.grid.points(), impl.grid.places(), places},
                {impl.levels[0].get()}, u, kEachBlock);
  size_t now = 0;
  const int passes = 2 * std::clamp(making.smoothing, 0, MostSmoothing);
  for (int i = 0; ok && i < passes; ++i) {
    u.shape[2] = i % 2 == 1 ? 1.0f : 0.0f;
    ok = run(Smooth, {places, marks, begins, impl.levels[now].get()},
             {impl.levels[1 - now].get()}, u, kEachBlock);
    now = 1 - now;
  }
  PhGpuBuffer *const levels = impl.levels[now].get();
  // Where those of each block begin among all.
  const auto add = [&](PhGpuBuffer &counts, PhGpuBuffer &before,
                       PhGpuBuffer &arguments, uint32_t most, uint32_t each) {
    const uint32_t groups = groupsOf(impl.room, kTallyWords);
    const Four sizes{impl.room, groups, most, each};
    return run(Tally, {&counts}, {tally}, sizes, groups) &&
           run(Sum, {}, {tally, &arguments}, sizes, 1) &&
           run(Place, {&counts, tally}, {&before}, sizes, groups);
  };
  impl.isMade =
      ok &&
      run(CountFaces, {places, marks, begins, levels},
          {impl.faces.get(), impl.met.get(), impl.cells.get()}, u,
          kEachBlock) &&
      add(*impl.met, *impl.vertexBegins, *impl.joints, impl.vertexRoom(), 1) &&
      add(*impl.faces, *impl.faceBegins, *impl.drawing, impl.faceRoom, 6) &&
      run(Vertices,
          {places, marks, begins, levels, impl.cells.get(),
           impl.vertexBegins.get()},
          {impl.vertices.get()}, u, kEachBlock) &&
      run(Faces,
          {places, marks, begins, levels, impl.cells.get(),
           impl.vertexBegins.get(), impl.faceBegins.get(), impl.vertices.get()},
          {impl.indices.get()}, u, kEachBlock);
  return impl.isMade;
}

PhMesh3dResource::View PhLiquidSurface::mesh() const {
  return _impl->isMade ? PhMesh3dResource::View::ofGpu(
                             *_impl->vertices, *_impl->indices, *_impl->drawing)
                       : PhMesh3dResource::View();
}

bool PhLiquidSurface::isOverflowing() const {
  return _impl->isMade &&
         (_impl->askedBlocks.isTooMuch || _impl->askedVertices.isTooMuch ||
          _impl->askedFaces.isTooMuch);
}

std::vector<PhMesh3d::Vertex> PhLiquidSurface::read() const {
  std::vector<PhMesh3d::Vertex> all;
  std::vector<uint8_t> arguments, vertices, indices;
  if (!_impl->isMade || !_impl->drawing->read(arguments) ||
      arguments.size() < kArgumentBytes || !_impl->vertices->read(vertices) ||
      !_impl->indices->read(indices))
    return all;
  uint32_t count = 0;
  std::memcpy(&count, arguments.data(), sizeof(count));
  all.resize(size_t(count) / 6 * 4);
  for (size_t face = 0; face < all.size() / 4; ++face) {
    std::array<uint32_t, 6> of;
    std::memcpy(of.data(), indices.data() + face * kFaceBytes, kFaceBytes);
    const std::array<uint32_t, 4> four{of[0], of[1], of[2], of[5]};
    for (size_t i = 0; i < 4; ++i)
      std::memcpy(&all[face * 4 + i],
                  vertices.data() + size_t(four[i]) * sizeof(PhMesh3d::Vertex),
                  sizeof(PhMesh3d::Vertex));
  }
  return all;
}

void PhLiquidSurface::release() { _impl = std::make_unique<Impl>(); }
