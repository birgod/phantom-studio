#include "render/PhGeometryPool.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuUploads.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kBlock = uint32_t{1} << 19;
// What needs more has a buffer of its own.
constexpr uint32_t kMost = kBlock / 4;
constexpr uint32_t kLeast = 256;
// Until what was given back is given out again: a frame that is still being
// recorded may draw with it, and another submission would write over it first.
constexpr auto kRest = std::chrono::seconds(1);

struct Block {
  std::shared_ptr<PhGpuBuffer> buffer;
  uint32_t used = 0; // from its start
  int places = 0;    // that are out
};

struct Rested {
  std::shared_ptr<Block> block;
  uint32_t offset;
  Clock::time_point since;
};

struct Kind {
  std::vector<std::shared_ptr<Block>> blocks; // the last one is being filled
  // Of each size, a power of two, in the order they came back.
  std::array<std::deque<Rested>, 32> rested;

  void drop(const std::shared_ptr<Block> &block) {
    for (auto &each : rested)
      std::erase_if(each,
                    [&](const Rested &one) { return one.block == block; });
    std::erase(blocks, block);
  }
};

struct Pool {
  std::mutex mutex;
  Kind vertices, indices;
  std::unique_ptr<PhGpuUploads> uploads; // of what is sent by itself
  PhGpuServer *teardownServer = nullptr;

  Kind &of(PhGpuBufferType type) {
    return type == PhGpuBufferType::Index ? indices : vertices;
  }
  void clear() {
    for (Kind *kind : {&vertices, &indices}) {
      for (const auto &block : kind->blocks)
        block->buffer->destroy();
      *kind = {};
    }
    uploads.reset();
  }
};

// Held by all that is out, which may outlive the rest of the process.
const std::shared_ptr<Pool> &pool() {
  static const auto one = std::make_shared<Pool>();
  return one;
}

std::shared_ptr<PhGpuBuffer> newBuffer(PhGpuDevice &device,
                                       PhGpuBufferType type, uint32_t bytes) {
  std::shared_ptr<PhGpuBuffer> made = device.newBuffer();
  made->setType(type);
  made->setUsage(PhGpuBufferUsage::Static);
  made->setSize(bytes);
  return made->create() ? made : nullptr;
}

} // namespace

struct PhGeometryPool::Place::Impl {
  std::shared_ptr<Pool> from;
  std::shared_ptr<Block> block; // none: a buffer of its own
  std::shared_ptr<PhGpuBuffer> buffer;
  uint32_t offset = 0, size = 0;

  ~Impl() {
    if (!block)
      return;
    std::lock_guard lock(from->mutex);
    Kind &kind = from->of(buffer->type());
    if (std::ranges::find(kind.blocks, block) == kind.blocks.end())
      return; // of a device that is gone
    // ⚠️ What a frame still draws with stays until it has: SDL sees to that.
    if (--block->places == 0 && block != kind.blocks.back())
      kind.drop(block);
    else
      kind.rested[static_cast<size_t>(std::countr_zero(size))].push_back(
          {block, offset, Clock::now()});
  }
};

PhGeometryPool::Place::Place() = default;
PhGeometryPool::Place::~Place() = default;
PhGeometryPool::Place::Place(Place &&) noexcept = default;
PhGeometryPool::Place &
PhGeometryPool::Place::operator=(Place &&) noexcept = default;

bool PhGeometryPool::Place::isValid() const {
  return _impl && _impl->buffer->isValid();
}
PhGpuBuffer &PhGeometryPool::Place::buffer() const { return *_impl->buffer; }
uint32_t PhGeometryPool::Place::offset() const { return _impl->offset; }
uint32_t PhGeometryPool::Place::size() const { return _impl->size; }

PhGeometryPool::Place PhGeometryPool::take(PhGpuDevice &device,
                                           PhGpuBufferType type,
                                           uint32_t bytes) {
  Place place;
  auto made = std::make_unique<Place::Impl>();
  if (bytes > kMost) {
    made->size = bytes;
    made->buffer = newBuffer(device, type, bytes);
    if (made->buffer)
      place._impl = std::move(made);
    return place;
  }
  made->size = std::bit_ceil(std::max(bytes, kLeast));
  made->from = pool();
  Pool &all = *made->from;
  std::lock_guard lock(all.mutex);
  if (auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
      server && all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Pool &all = *pool();
      std::lock_guard lock(all.mutex);
      all.clear();
      all.teardownServer = nullptr;
    });
  }
  Kind &kind = all.of(type);
  auto &rested = kind.rested[static_cast<size_t>(std::countr_zero(made->size))];
  if (!rested.empty() && Clock::now() - rested.front().since > kRest) {
    made->block = std::move(rested.front().block);
    made->offset = rested.front().offset;
    rested.pop_front();
  } else {
    if (kind.blocks.empty() || kind.blocks.back()->used + made->size > kBlock) {
      auto buffer = newBuffer(device, type, kBlock);
      if (!buffer)
        return place;
      if (!kind.blocks.empty() && kind.blocks.back()->places == 0)
        kind.drop(std::shared_ptr(kind.blocks.back()));
      kind.blocks.push_back(std::make_shared<Block>(std::move(buffer)));
    }
    made->block = kind.blocks.back();
    made->offset = made->block->used;
    made->block->used += made->size;
  }
  ++made->block->places;
  made->buffer = made->block->buffer;
  place._impl = std::move(made);
  return place;
}

bool PhGeometryPool::send(PhGpuDevice &device, const Place &place,
                          std::span<const uint8_t> data, PhGpuUploads *with) {
  if (!place.isValid() || data.size() > place.size())
    return false;
  if (with)
    return with->add(place.buffer(), data, place.offset());
  Pool &all = *pool();
  std::lock_guard lock(all.mutex);
  if (!all.uploads)
    all.uploads = device.newUploads();
  return all.uploads->add(place.buffer(), data, place.offset()) &&
         all.uploads->send();
}