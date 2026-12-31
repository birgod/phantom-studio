#include "render/PhSpriteBatch2d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "render/PhTargetTerms.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace {

// Must match sprite_batch.vert.hlsl's Input.
struct Instance {
  float x[4], y[4], origin[4]; // the first, second and last column of the mvp
  float corners[4];            // u and v at (0, 0), and at (1, 1)
  float part[4];               // PhColorBlock2d's
  float tint[4];
};
static_assert(sizeof(Instance) == 96);

using PipelineKey = std::pair<PhGpuTextureFormat, PhGpuSampleCount>;

// Of the whole process, and dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shader;
  std::map<PipelineKey, std::unique_ptr<PhGpuPipeline>> pipelines;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache one;
  return one;
}

bool ensureShader(Cache &all, PhGpuDevice &device) {
  if (all.shader)
    return true;
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile(
          "exe://shader/sprite_batch.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/sprite_batch.frag.spv")) {
    PH_LOG_ERROR("PhSpriteBatch2d: failed to load its shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;
  all.shader = std::move(shader);
  return true;
}

PhGpuPipeline *pipelineFor(const PipelineKey &key) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  Cache &all = cache();
  std::lock_guard lock(all.mutex);
  if (all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &all = cache();
      std::lock_guard lock(all.mutex);
      all.pipelines.clear();
      all.shader.reset();
      all.teardownServer = nullptr;
    });
  }
  auto &made = all.pipelines[key];
  if (made)
    return made.get();
  if (!ensureShader(all, *server->device()))
    return nullptr;
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = all.shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.vertexBindings = {{0, sizeof(Instance), PhGpuVertexInputRate::Instance}};
  desc.vertexAttributes = {
      {0, 0, PhGpuVertexFormat::Float4, offsetof(Instance, x)},
      {1, 0, PhGpuVertexFormat::Float4, offsetof(Instance, y)},
      {2, 0, PhGpuVertexFormat::Float4, offsetof(Instance, origin)},
      {3, 0, PhGpuVertexFormat::Float4, offsetof(Instance, corners)},
      {4, 0, PhGpuVertexFormat::Float4, offsetof(Instance, part)},
      {5, 0, PhGpuVertexFormat::Float4, offsetof(Instance, tint)},
  };
  desc.colorAttachmentFormats = {key.first};
  desc.sampleCount = key.second;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  auto pipeline = server->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhSpriteBatch2d: pipeline create failed");
    return nullptr;
  }
  made = std::move(pipeline);
  return made.get();
}

} // namespace

struct PhSpriteBatch2d::Impl {
  struct Picture {
    PhGpuTexture *texture;
    PhGpuSampler *sampler;
    bool operator==(const Picture &) const = default;
  };
  std::vector<Instance> instances;
  std::vector<Picture> pictures; // of each
  std::unique_ptr<PhGpuBuffer> buffer;
};

PhSpriteBatch2d::PhSpriteBatch2d() : _impl(std::make_unique<Impl>()) {}
PhSpriteBatch2d::~PhSpriteBatch2d() = default;

void PhSpriteBatch2d::clear() {
  _impl->instances.clear();
  _impl->pictures.clear();
}

size_t PhSpriteBatch2d::size() const { return _impl->instances.size(); }

void PhSpriteBatch2d::add(const Sprite &sprite) {
  if (!sprite.texture || !sprite.texture->isValid() || !sprite.sampler ||
      !sprite.sampler->isValid())
    return;
  Instance &made = _impl->instances.emplace_back();
  _impl->pictures.push_back({sprite.texture, sprite.sampler});
  for (int row = 0; row < 4; ++row) {
    made.x[row] = sprite.mvp(row, 0);
    made.y[row] = sprite.mvp(row, 1);
    made.origin[row] = sprite.mvp(row, 3);
  }
  // The picture's first row is at the top, where y is 1.
  const auto along = [](float at, bool flips, float from, float length) {
    return from + (flips ? 1.0f - at : at) * length;
  };
  const PhRectf &source = sprite.source;
  for (int end = 0; end < 2; ++end) {
    const auto at = static_cast<float>(end);
    made.corners[end * 2] =
        along(at, sprite.flipHorizontal, source.x(), source.width());
    made.corners[end * 2 + 1] =
        along(1.0f - at, sprite.flipVertical, source.y(), source.height());
  }
  PhColorBlock2d block{};
  block.showPart(source, *sprite.texture);
  std::ranges::copy(block.part, made.part);
  const PhColor &tint = sprite.tint;
  const float color[] = {tint.r, tint.g, tint.b, tint.a};
  std::ranges::copy(color, made.tint);
}

bool PhSpriteBatch2d::upload() {
  if (_impl->instances.empty())
    return true;
  const size_t bytes = _impl->instances.size() * sizeof(Instance);
  auto &buffer = _impl->buffer;
  if (!buffer || !buffer->isValid() || buffer->size() < bytes) {
    buffer.reset();
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device() || bytes > UINT32_MAX / 2)
      return false;
    auto made = server->device()->newBuffer();
    made->setType(PhGpuBufferType::Vertex);
    made->setUsage(PhGpuBufferUsage::Stream);
    made->setSize(static_cast<uint32_t>(bytes + bytes / 2));
    if (!made->create())
      return false;
    buffer = std::move(made);
  }
  return buffer->update(PhByteArray(
      reinterpret_cast<const uint8_t *>(_impl->instances.data()), bytes));
}

bool PhSpriteBatch2d::draw(PhGpuCommandBuffer &commands, size_t first,
                           size_t last, PhGpuTextureFormat format,
                           PhGpuSampleCount samples) const {
  last = std::min(last, size());
  if (first >= last)
    return true;
  PhGpuPipeline *pipeline = pipelineFor({format, samples});
  if (!pipeline || !_impl->buffer)
    return false;
  commands.bindGraphicsPipeline(*pipeline);
  while (first < last) {
    const Impl::Picture picture = _impl->pictures[first];
    size_t end = first + 1;
    while (end < last && _impl->pictures[end] == picture)
      ++end;
    commands.bindVertexBuffer(0, *_impl->buffer,
                              static_cast<uint32_t>(first * sizeof(Instance)));
    commands.bindFragmentSampler(0, *picture.texture, *picture.sampler);
    PhColorBlock2d block =
        phColorBlock2d(phHoldsLinearLight(picture.texture->format()),
                       phHoldsLinearLight(format));
    block.colorSpaces[1] = phTargetTerms(format);
    commands.pushFragmentUniformData(
        0,
        PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
    commands.draw(6, static_cast<uint32_t>(end - first));
    first = end;
  }
  return true;
}
