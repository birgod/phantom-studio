#include "render/PhGpuPoints.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace {

// Buffers nobody holds any more, for the next points: a graph makes new ones
// every frame. Never destroyed, as points may be let go of after everything
// else.
struct Pool {
  // A graph gives back what it made the last time as it makes the next, so
  // this many are enough however long it is.
  static constexpr size_t kMostIdle = 4;

  std::mutex mutex;
  std::vector<std::unique_ptr<PhGpuBuffer>> idle; // the last given back last
  PhGpuServer *server = nullptr;
  // Another with every device: a buffer of the last one is not kept.
  uint64_t device = 0;
};

Pool &pool() {
  static Pool *const kept = new Pool;
  return *kept;
}

void giveBack(PhGpuBuffer *buffer, uint64_t device) {
  std::unique_ptr<PhGpuBuffer> given(buffer);
  std::unique_ptr<PhGpuBuffer> dropped;
  Pool &from = pool();
  std::lock_guard lock(from.mutex);
  if (device != from.device || !from.server)
    return;
  if (from.idle.size() >= Pool::kMostIdle) {
    dropped = std::move(from.idle.front());
    from.idle.erase(from.idle.begin());
  }
  from.idle.push_back(std::move(given));
}

} // namespace

std::shared_ptr<PhGpuBuffer> PhGpuPoints::newBuffer(uint32_t count) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || count == 0 || count > MostPoints)
    return nullptr;
  const uint32_t bytes = count * Stride;
  Pool &from = pool();
  std::unique_ptr<PhGpuBuffer> buffer;
  uint64_t device = 0;
  {
    std::lock_guard lock(from.mutex);
    if (from.server != server) {
      from.server = server;
      from.idle.clear();
      ++from.device;
      server->addDeviceTeardownHandler([] {
        Pool &dropped = pool();
        std::lock_guard held(dropped.mutex);
        dropped.idle.clear();
        dropped.server = nullptr;
      });
    }
    device = from.device;
    // The smallest that will do, unless most of it would go to waste.
    auto best = from.idle.end();
    for (auto each = from.idle.begin(); each != from.idle.end(); ++each)
      if ((*each)->size() >= bytes && (*each)->size() / 4 <= bytes &&
          (best == from.idle.end() || (*each)->size() < (*best)->size()))
        best = each;
    if (best != from.idle.end()) {
      buffer = std::move(*best);
      from.idle.erase(best);
    }
  }
  if (!buffer) {
    buffer = server->device()->newBuffer();
    buffer->setType(PhGpuBufferType::Vertex);
    buffer->setComputeWritable(true);
    buffer->setComputeReadable(true);
    // Some more, for a count that wobbles from frame to frame.
    buffer->setSize(static_cast<uint32_t>(
        std::min<uint64_t>(uint64_t(bytes) * 9 / 8 / 256 * 256 + 256,
                           uint64_t(MostPoints) * Stride)));
    if (!buffer->create())
      return nullptr;
  }
  return {buffer.release(),
          [device](PhGpuBuffer *given) { giveBack(given, device); }};
}

std::vector<PhGpuPoint> PhGpuPoints::read() const {
  std::vector<PhGpuPoint> points;
  std::vector<uint8_t> bytes;
  if (!_buffer || _count == 0 || !_buffer->read(bytes))
    return points;
  points.resize(_count);
  std::memcpy(points.data(), bytes.data(), points.size() * sizeof(PhGpuPoint));
  return points;
}

PH_REGISTRATION {
  PhType<PhGpuPoints>("GpuPoints")
      .module("Render")
      .typeMeta(PhMeta::Description,
                "Points that stay on the GPU, as a points pin carries them.")
      .readOnlyProperty("count", &PhGpuPoints::count)
      .meta(PhMeta::Description, "How many there are, those not shown too.");
}
