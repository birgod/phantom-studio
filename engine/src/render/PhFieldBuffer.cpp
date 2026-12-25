#include "render/PhFieldBuffer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

namespace {

// As distance_field.hlsli reads it; the values follow. air_field.hlsli has one
// as long.
struct Header {
  float origin[3];
  float cell;
  uint32_t corners[3];
  uint32_t unused;
};
static_assert(sizeof(Header) == 32);

// As air_field.comp.hlsl reads it.
struct AirUniform {
  uint32_t cells[3];
  uint32_t at;
  float cell;
  float unused[3]{};
};
static_assert(sizeof(AirUniform) == 32);

constexpr uint32_t kThreads = 4;

uint32_t stepsOf(size_t bytes) {
  return uint32_t((sizeof(Header) + bytes + 15) / 16);
}
uint32_t stepsOf(const PhDistanceField &field) {
  return stepsOf(field.values.size() * sizeof(float));
}
uint32_t stepsOf(const PhVolumeFlow &flow) {
  return stepsOf(size_t{8} * flow.cells[0] * flow.cells[1] * flow.cells[2]);
}

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuComputePipeline> air;
  std::unique_ptr<PhGpuSampler> exact;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

bool ensure(PipelineCache &cache) {
  std::lock_guard lock(cache.mutex);
  if (cache.air)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.air.reset();
      dropped.exact.reset();
      dropped.teardownServer = nullptr;
    });
  }
  auto sampler = server->device()->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/air_field.comp.spv";
  desc.samplers = 1;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = desc.threadsY = desc.threadsZ = kThreads;
  auto made = server->device()->newComputePipeline();
  if (!sampler->create() || !made->create(desc))
    return false;
  cache.exact = std::move(sampler);
  cache.air = std::move(made);
  return true;
}

} // namespace

PhFieldBuffer::PhFieldBuffer() = default;
PhFieldBuffer::~PhFieldBuffer() = default;

void PhFieldBuffer::hold(
    std::vector<std::shared_ptr<const PhDistanceField>> fields,
    const std::vector<PhVolumeFlow> &flows) {
  std::vector<PhVolumeFlow> airs;
  for (const PhVolumeFlow &flow : flows)
    if (flow.texture && std::ranges::find(airs, flow) == airs.end())
      airs.push_back(flow);
  const auto isHeld = [this](const auto &field) {
    return !field ||
           std::ranges::find(_held, field, &Held::field) != _held.end();
  };
  if (!std::ranges::all_of(fields, isHeld)) {
    _held.clear();
    _fieldSize = 0;
    for (auto &field : fields)
      if (!isHeld(field)) {
        const uint32_t steps = stepsOf(*field);
        _held.push_back({std::move(field), _fieldSize});
        _fieldSize += steps;
      }
    _stale = true;
  }
  // Written anew each time, wherever that is.
  _air.clear();
  _size = _fieldSize;
  for (const PhVolumeFlow &flow : airs) {
    _air.push_back({flow, _size});
    _size += stepsOf(flow);
  }
}

float PhFieldBuffer::at(const PhDistanceField *field) const {
  for (const Held &held : _held)
    if (held.field.get() == field)
      return float(held.at);
  return 0.0f;
}

float PhFieldBuffer::at(const PhVolumeFlow &flow) const {
  for (const Air &air : _air)
    if (air.flow == flow)
      return float(air.at);
  return 0.0f;
}

bool PhFieldBuffer::upload(PhGpuDevice &device) {
  const uint32_t bytes = std::max(_size, 2u) * 16;
  if (!_buffer || _buffer->size() < bytes) {
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setUsage(PhGpuBufferUsage::Stream);
    made->setSize(bytes);
    if (!made->create())
      return false;
    _buffer = std::move(made);
    _stale = true;
  }
  if (!_stale)
    return true;
  std::vector<uint8_t> all(size_t{_fieldSize} * 16);
  for (const Held &held : _held) {
    const PhDistanceField &field = *held.field;
    const Header header{{field.origin.x(), field.origin.y(), field.origin.z()},
                        field.cell,
                        {field.corners[0], field.corners[1], field.corners[2]},
                        0};
    uint8_t *const to = all.data() + size_t{held.at} * 16;
    std::memcpy(to, &header, sizeof(header));
    std::memcpy(to + sizeof(header), field.values.data(),
                field.values.size() * sizeof(float));
  }
  if (!all.empty() && !_buffer->update(PhByteArray(all.data(), all.size())))
    return false;
  _stale = false;
  return true;
}

bool PhFieldBuffer::write(PhGpuCommandBuffer &commands) {
  if (_air.empty())
    return true;
  PipelineCache &cache = pipelineCache();
  if (!_buffer || !ensure(cache))
    return false;
  PhGpuBuffer *const written[] = {_buffer.get()};
  // Beside the meshes', and each in a place of its own.
  if (!commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline(*cache.air);
  for (const auto &[flow, at] : _air) {
    const AirUniform uniform{
        {flow.cells[0], flow.cells[1], flow.cells[2]}, at * 16, flow.cell};
    commands.bindComputeSampler(0, *flow.texture, *cache.exact);
    commands.pushComputeUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                       sizeof(uniform)));
    const auto groups = [](uint32_t count) {
      return (count + kThreads - 1) / kThreads;
    };
    commands.dispatch(groups(flow.cells[0]), groups(flow.cells[1]),
                      groups(flow.cells[2]));
  }
  commands.endComputePass();
  return true;
}

void PhFieldBuffer::release() {
  _buffer.reset();
  _stale = true;
}
