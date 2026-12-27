#include "render/PhPointLinks.hpp"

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
#include "render/PhFog.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhPointGrid.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhSight.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace {

constexpr uint32_t kThreads = 64;

struct FindUniform {
  uint32_t counts[4]{};
  float how[4]{};
};

struct DrawUniform {
  float viewProjection[16]{};
  float model[16]{};
  float eye[4]{};
  float away[4]{};
  float tint[4]{};
  float how[4]{};
};
static_assert(sizeof(DrawUniform) == 192);

struct DrawKey {
  PhGpuTextureFormat colorFormat;
  bool hasDepth;
  PhGpuSampleCount samples;
  bool additive;
  bool soft;
  bool marks;
  auto operator<=>(const DrawKey &) const = default;
};

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuComputePipeline> find;
  // [soft][marks]
  std::array<std::array<std::unique_ptr<PhGpuShader>, 2>, 2> shaders;
  std::map<DrawKey, std::unique_ptr<PhGpuPipeline>> draws;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuServer *gpuServer() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server && server->device() ? server : nullptr;
}

// Under the cache's lock.
void dropAtTeardown(PipelineCache &cache, PhGpuServer &server) {
  if (cache.teardownServer == &server)
    return;
  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    PipelineCache &dropped = pipelineCache();
    std::lock_guard held(dropped.mutex);
    dropped.find.reset();
    dropped.draws.clear();
    dropped.shaders = {};
    dropped.teardownServer = nullptr;
  });
}

PhGpuComputePipeline *findPipeline(PhGpuServer &server) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (cache.find)
    return cache.find.get();
  dropAtTeardown(cache, server);
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/point_links.comp.spv";
  desc.readOnlyStorageBuffers = 3;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = server.device()->newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  cache.find = std::move(made);
  return cache.find.get();
}

PhGpuPipeline *drawPipeline(PhGpuServer &server, const DrawKey &key) {
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.draws[key];
  if (slot)
    return slot.get();
  dropAtTeardown(cache, server);
  auto &shader = cache.shaders[key.soft][key.marks];
  if (!shader) {
    auto made = server.device()->newShader();
    if (!made->loadVertexBytecodeFromFile(
            key.marks ? "exe://shader/point_link_mark.vert.spv"
                      : "exe://shader/point_link.vert.spv") ||
        !made->loadFragmentBytecodeFromFile(
            std::string("exe://shader/particle") + (key.soft ? "_soft" : "") +
            (key.marks ? "_mark" : "") + ".frag.spv"))
      return nullptr;
    made->setVertexUniformBufferCount(2);
    made->setVertexStorageBufferCount(1);
    made->setFragmentUniformBufferCount(1);
    made->setFragmentSamplerCount(key.soft ? 1 : 0);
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
  if (key.marks) {
    desc.depthWriteEnable = true;
    phLeaveMark(desc);
  }
  auto pipeline = server.device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  slot = std::move(pipeline);
  return slot.get();
}

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

} // namespace

struct PhPointLinks::Impl {
  PhPointGrid grid;
  std::unique_ptr<PhGpuBuffer> lines;
  uint32_t count = 0; // of the lines there is room for, some of them none
};

PhPointLinks::PhPointLinks() : _impl(std::make_unique<Impl>()) {}
PhPointLinks::~PhPointLinks() = default;

bool PhPointLinks::find(PhGpuCommandBuffer &commands, const Finding &finding,
                        uint32_t room) {
  clear();
  const uint32_t count = std::min(finding.count, MostPoints);
  if (!finding.points || count < 2 || !(finding.distance > 0.0f) ||
      finding.most < 1)
    return true;
  PhGpuServer *server = gpuServer();
  PhGpuComputePipeline *pipeline = server ? findPipeline(*server) : nullptr;
  if (!pipeline)
    return false;
  const auto most =
      static_cast<uint32_t>(std::min(finding.most, int(MostOfEach)));
  room = std::clamp(room, count, MostPoints);
  const auto bytes = static_cast<uint32_t>(room * most * sizeof(Line));
  if (!_impl->lines || _impl->lines->size() < bytes) {
    auto made = server->device()->newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(bytes);
    if (!made->create())
      return false;
    _impl->lines = std::move(made);
  }
  PhPointGrid::Source source;
  source.buffer = finding.points;
  source.layout = finding.layout;
  source.count = count;
  if (!_impl->grid.build(commands, source, finding.distance, room))
    return false;

  FindUniform uniform;
  uniform.counts[0] = count;
  uniform.counts[1] = most;
  uniform.counts[2] = _impl->grid.placeMask();
  uniform.counts[3] = finding.layout == PhPointLayout::Full ? 1 : 0;
  uniform.how[0] = finding.distance;
  uniform.how[1] = std::max(finding.opacity, 0.0f);
  uniform.how[2] = finding.colored ? 0.0f : 1.0f;
  // In place: a draw of the last ones comes before in the queue.
  PhGpuBuffer *const written[] = {_impl->lines.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {finding.points, _impl->grid.points(),
                               _impl->grid.places()};
  commands.bindComputePipeline(*pipeline);
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, bytesOf(uniform));
  commands.dispatch((count + kThreads - 1) / kThreads);
  commands.endComputePass();
  _impl->count = count * most;
  return true;
}

void PhPointLinks::clear() { _impl->count = 0; }
bool PhPointLinks::isEmpty() const { return _impl->count == 0; }

void PhPointLinks::draw(PhGpuCommandBuffer &commands, const View &view) const {
  PhGpuServer *server = gpuServer();
  if (_impl->count == 0 || !server || view.viewportHeight <= 0.0f)
    return;
  PhGpuSampler *const depthSampler = view.sceneDepth && view.softness > 0.0f
                                         ? PhSceneDepth::sampler()
                                         : nullptr;
  const bool soft = depthSampler != nullptr;
  PhGpuPipeline *pipeline =
      drawPipeline(*server, {view.colorFormat, view.hasDepth, view.sampleCount,
                             view.additive, soft, view.mark.has_value()});
  if (!pipeline)
    return;

  DrawUniform u;
  std::memcpy(u.viewProjection, view.viewProjection.data(),
              sizeof(u.viewProjection));
  std::memcpy(u.model, view.model.data(), sizeof(u.model));
  const PhSight sight(view.viewProjection);
  sight.write(u.eye, view.cameraPosition);
  for (int i = 0; i < 3; ++i)
    u.away[i] = sight.forward[i];
  u.away[3] = -sight.forward.dot(view.cameraPosition.toEigen());
  u.tint[0] = view.tint.r;
  u.tint[1] = view.tint.g;
  u.tint[2] = view.tint.b;
  u.tint[3] = view.tint.a;
  u.how[0] = std::max(view.width, 0.0f);
  const Eigen::Matrix4f vp = view.viewProjection.toEigen();
  u.how[1] = 2.0f / (std::max(vp.row(1).head<3>().norm(), 1e-6f) *
                     view.viewportHeight);
  u.how[2] = std::max(view.brightness, 0.0f);
  // particle.frag.hlsl's. The masks go by the light of the view.
  const PhMark mark = view.mark.value_or(PhMark());
  const float look[8] = {
      view.additive ? 1.0f : 0.0f,
      0.0f,
      0.0f,
      view.mark || phHoldsLinearLight(view.colorFormat) ? 0.0f : 1.0f,
      soft ? 1.0f / view.softness : 0.0f,
      static_cast<float>(mark.picture),
      static_cast<float>(mark.thing)};

  commands.bindGraphicsPipeline(*pipeline);
  commands.pushVertexUniformData(0, bytesOf(u));
  commands.pushVertexUniformData(
      1, bytesOf(view.fog ? *view.fog : PhFogUniform()));
  commands.pushFragmentUniformData(0, bytesOf(look));
  PhGpuBuffer *const read[] = {_impl->lines.get()};
  commands.bindVertexStorageBuffers(0, read);
  if (soft)
    commands.bindFragmentSampler(0, *view.sceneDepth, *depthSampler);
  commands.draw(_impl->count * 6);
}

std::vector<PhPointLinks::Line> PhPointLinks::read() const {
  std::vector<Line> there;
  std::vector<uint8_t> bytes;
  if (_impl->count == 0 || !_impl->lines->read(bytes))
    return there;
  for (uint32_t i = 0; i < _impl->count; ++i) {
    Line line;
    std::memcpy(&line, bytes.data() + size_t(i) * sizeof(Line), sizeof(Line));
    if ((line.ends[0].color[1] | line.ends[1].color[1]) >> 16 != 0)
      there.push_back(line);
  }
  return there;
}

void PhPointLinks::release() {
  clear();
  _impl->grid.release();
  _impl->lines.reset();
}
