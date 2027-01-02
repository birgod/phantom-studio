#include "render/PhTransitionRenderer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>

namespace {

struct Vertex {
  float x, y, u, v;
};

struct VertUniform {
  float mvp[16];
};

struct FragUniform {
  float params[4];        // progress, opacity, softness, grain
  float way[4];           // cosine and sine, width by height, height in pixels
  float color[4];         // as seen on screen; of Tiles, how many
  int32_t colorSpaces[4]; // x: pictures hold linear light, y: target takes it,
                          // z: the transition, w: reversed
};

} // namespace

struct PhTransitionRenderer::Impl {
  std::optional<PhGpuSampleCount> samples;
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  PhGpuTextureFormat pipelineFormat = PhGpuTextureFormat::Unknown;
  std::unique_ptr<PhGpuBuffer> vb;
  std::unique_ptr<PhGpuBuffer> ib;

  bool ensure(PhGpuTextureFormat format);
};

bool PhTransitionRenderer::Impl::ensure(PhGpuTextureFormat format) {
  if (pipeline && pipelineFormat == format)
    return true;
  pipeline.reset();
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  if (!shader) {
    auto sh = device->newShader();
    if (!sh->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
        !sh->loadFragmentBytecodeFromFile("exe://shader/transition.frag.spv"))
      return false;
    sh->setVertexUniformBufferCount(1);
    sh->setFragmentSamplerCount(3);
    sh->setFragmentUniformBufferCount(1);
    if (!sh->create() || !sh->isValid())
      return false;
    shader = std::move(sh);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  PhGpuVertexAttribute pos;
  pos.location = 0;
  pos.binding = 0;
  pos.format = PhGpuVertexFormat::Float2;
  pos.offset = 0;
  desc.vertexAttributes.push_back(pos);
  PhGpuVertexAttribute uv;
  uv.location = 1;
  uv.binding = 0;
  uv.format = PhGpuVertexFormat::Float2;
  uv.offset = sizeof(float) * 2;
  desc.vertexAttributes.push_back(uv);
  PhGpuVertexBinding binding;
  binding.binding = 0;
  binding.stride = sizeof(Vertex);
  binding.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(binding);

  // Drawn wherever 2D layers are drawn, so built the way they are.
  desc.colorAttachmentFormats.push_back(format);
  desc.sampleCount = samples.value_or(gs->msaaSampleCount());
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  // Premultiplied over: what the shader returns already carries its alpha.
  desc.blendEnable = true;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.alphaBlendOp = PhGpuBlendOp::Add;
  desc.srcColorBlendFactor = PhGpuBlendFactor::One;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;

  auto pipe = device->newPipeline();
  pipe->setDescriptor(desc);
  if (!pipe->create())
    return false;
  pipeline = std::move(pipe);
  pipelineFormat = format;
  if (vb && ib)
    return true;

  // The layout the canvas compositor uses: a 2D target's first row is the top
  // of the frame.
  const Vertex verts[4] = {
      {0.0f, 0.0f, 0.0f, 1.0f},
      {1.0f, 0.0f, 1.0f, 1.0f},
      {1.0f, 1.0f, 1.0f, 0.0f},
      {0.0f, 1.0f, 0.0f, 0.0f},
  };
  auto vertBuf = device->newBuffer();
  vertBuf->setType(PhGpuBufferType::Vertex);
  vertBuf->setUsage(PhGpuBufferUsage::Static);
  vertBuf->setSize(sizeof(verts));
  if (!vertBuf->create())
    return false;
  vertBuf->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts), sizeof(verts)));

  const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
  auto idxBuf = device->newBuffer();
  idxBuf->setType(PhGpuBufferType::Index);
  idxBuf->setUsage(PhGpuBufferUsage::Static);
  idxBuf->setSize(sizeof(indices));
  if (!idxBuf->create())
    return false;
  idxBuf->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)));

  vb = std::move(vertBuf);
  ib = std::move(idxBuf);
  return true;
}

PhTransitionRenderer::PhTransitionRenderer(
    std::optional<PhGpuSampleCount> samples)
    : _impl(std::make_unique<Impl>()) {
  _impl->samples = samples;
}
PhTransitionRenderer::~PhTransitionRenderer() = default;

void PhTransitionRenderer::draw(PhGpuCommandBuffer &cb, const PhMatrix4f &mvp,
                                const PhTransitionLook &look,
                                PhGpuTexture &from, PhGpuTexture &to,
                                PhGpuSampler &sampler, float progress,
                                float opacity, PhGpuTextureFormat colorFormat) {
  if (!_impl->ensure(colorFormat))
    return;
  // A cut is a crossfade that has already finished.
  const float t = look.kind == PhTransition::Cut ? 1.0f : progress;
  const PhTransition kind =
      look.kind == PhTransition::Cut ||
              (look.kind == PhTransition::Pattern && !look.pattern)
          ? PhTransition::Crossfade
          : look.kind;

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vb, 0);
  cb.bindIndexBuffer(*_impl->ib, 0, true);

  VertUniform vu{};
  std::memcpy(vu.mvp, mvp.data(), sizeof(vu.mvp));
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));

  cb.bindFragmentSampler(0, from, sampler);
  cb.bindFragmentSampler(1, to, sampler);
  cb.bindFragmentSampler(2, look.pattern ? *look.pattern : to, sampler);

  FragUniform fu{};
  fu.params[0] = t;
  fu.params[1] = opacity;
  fu.params[2] = std::clamp(look.softness, 0.0f, 1.0f);
  fu.params[3] = std::max(1.0f, look.grain);
  const float angle = look.angle * std::numbers::pi_v<float> / 180.0f;
  fu.way[0] = std::cos(angle);
  fu.way[1] = std::sin(angle);
  const auto width = static_cast<float>(std::max(1u, from.width()));
  const auto height = static_cast<float>(std::max(1u, from.height()));
  fu.way[2] = width / height;
  fu.way[3] = height;
  fu.color[0] = look.color.r;
  fu.color[1] = look.color.g;
  fu.color[2] = look.color.b;
  fu.color[3] = look.color.a;
  if (kind == PhTransition::Tiles)
    fu.color[0] = static_cast<float>(std::max(look.tiles, 1));
  fu.colorSpaces[0] = phHoldsLinearLight(from.format()) ? 1 : 0;
  fu.colorSpaces[1] = phHoldsLinearLight(colorFormat) ? 1 : 0;
  fu.colorSpaces[2] = static_cast<int32_t>(kind);
  fu.colorSpaces[3] = look.reverse ? 1 : 0;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));

  cb.drawIndexed(6, 1, 0, 0, 0);
}
