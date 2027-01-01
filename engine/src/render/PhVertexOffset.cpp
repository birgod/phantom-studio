#include "render/PhVertexOffset.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMeshPlacements.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>

namespace {

struct PipelineCache {
  // By the shader, then by what it draws.
  std::map<std::string, std::map<std::string, PhVertexOffset::Made>> made;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

// The start of surface_vertex.hlsli's block for instances, with the first of
// them.
struct TransformBlock {
  float viewProjection[16];
  float model[16] = {};
};
// The same for placements, which are drawn as they lie.
struct PlacedBlock {
  float viewProjection[16];
  uint32_t placing[4] = {};
};

void push(PhGpuCommandBuffer &commands, uint32_t slot, const void *data,
          size_t size) {
  commands.pushVertexUniformData(
      slot, PhByteArray(static_cast<const uint8_t *>(data), size));
}

void bindParameters(PhGpuCommandBuffer &commands,
                    const PhVertexOffset &offset) {
  if (!offset.parameters.empty())
    push(commands, 1, offset.parameters.data(), offset.parameters.size());
  for (size_t slot = 0; slot < offset.textures.size(); ++slot)
    if (const auto texture = PhVertexOffset::bound(offset.textures[slot]))
      commands.bindVertexSampler(static_cast<uint32_t>(slot),
                                 *texture->gpuTexture(),
                                 *texture->gpuSampler());
}

} // namespace

void phTakeSecondTexCoords(PhGpuGraphicsPipelineDesc &pipeline, bool hasThem) {
  PhGpuVertexAttribute attribute;
  if (!hasThem)
    attribute = pipeline.vertexAttributes.at(3);
  attribute.location = 4;
  attribute.format = PhGpuVertexFormat::Float2;
  attribute.binding = hasThem ? 1 : 0;
  pipeline.vertexAttributes.push_back(attribute);
  if (!hasThem)
    return;
  PhGpuVertexBinding binding;
  binding.binding = 1;
  binding.stride = sizeof(PhVector2f);
  binding.inputRate = PhGpuVertexInputRate::Vertex;
  pipeline.vertexBindings.push_back(binding);
}

bool PhVertexOffset::load(PhGpuShader &shader, bool placed) const {
  shader.setVertexUniformBufferCount(parameters.empty() ? 1 : 2);
  shader.setVertexSamplerCount(static_cast<uint32_t>(textures.size()));
  shader.setVertexStorageBufferCount(placed ? 3 : 0);
  return shader.loadVertexBytecodeFromFile(
      this->shader + (placed ? "_placed" : "_instanced") + ".vert.spv");
}

void PhVertexOffset::bind(PhGpuCommandBuffer &commands,
                          const PhMatrix4f &viewProjection,
                          const PhMatrix4f &model) const {
  TransformBlock block;
  std::memcpy(block.viewProjection, viewProjection.data(),
              sizeof(block.viewProjection));
  std::memcpy(block.model, model.data(), sizeof(block.model));
  push(commands, 0, &block, sizeof(block));
  bindParameters(commands, *this);
}

void PhVertexOffset::bind(PhGpuCommandBuffer &commands,
                          const PhMatrix4f &viewProjection,
                          const PhMeshPlacements &placements) const {
  PlacedBlock block;
  std::memcpy(block.viewProjection, viewProjection.data(),
              sizeof(block.viewProjection));
  block.placing[2] = placements.joints;
  block.placing[3] = placements.jointsAt;
  push(commands, 0, &block, sizeof(block));
  // Declared, though not read: there is no order to draw them in.
  PhGpuBuffer *const buffers[] = {placements.buffer, placements.buffer,
                                  placements.boundPoses()};
  commands.bindVertexStorageBuffers(0, buffers);
  bindParameters(commands, *this);
}

std::shared_ptr<PhTextureResource>
PhVertexOffset::bound(const std::shared_ptr<PhTextureResource> &texture) {
  auto there = texture && texture->isGpuReady()
                   ? texture
                   : PhSurfaceMaterial3dResource::whiteTexture();
  return there && there->gpuTexture() && there->gpuSampler() ? there : nullptr;
}

void PhVertexOffset::combine(uint64_t &signature) const {
  PhHash::combineFloats(signature, &reach, 1);
  combine(signature, shader, parameters, textures);
}

void PhVertexOffset::combine(
    uint64_t &signature, const std::string &shader,
    const std::vector<uint8_t> &parameters,
    const std::vector<std::shared_ptr<PhTextureResource>> &textures) {
  PhHash::Stream stream;
  stream << shader
         << std::string_view(reinterpret_cast<const char *>(parameters.data()),
                             parameters.size());
  for (const auto &texture : textures) {
    stream << static_cast<const void *>(texture.get());
    if (!texture)
      continue;
    stream << texture->isGpuReady() << texture->version();
    // Another picture each time, which nothing else tells.
    static std::atomic<uint64_t> moment = 0;
    if (texture->isLive())
      stream << ++moment;
  }
  PhHash::combine(signature, stream.value());
}

PhGpuPipeline *PhVertexOffset::pipelineOf(const std::string &shader,
                                          const std::string &name,
                                          const std::function<Made()> &make) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  PipelineCache &cache = pipelineCache();
  // The cache outlives the server, whose device its pipelines belong to.
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      pipelineCache().made.clear();
      pipelineCache().teardownServer = nullptr;
    });
  }
  Made &made = cache.made[shader][name];
  if (!made.pipeline || !made.pipeline->isValid())
    made = make();
  return made.pipeline.get();
}

void PhVertexOffset::drop(const std::string &shader) {
  const std::lock_guard render(PhGpuServer::renderMutex());
  pipelineCache().made.erase(shader);
}
