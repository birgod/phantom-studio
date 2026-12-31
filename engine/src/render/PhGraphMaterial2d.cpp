#include "render/PhGraphMaterial2d.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "render/PhGraphPasses.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "render/PhTargetTerms.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cstring>
#include <utility>

namespace {

// The start of the shader's block (PhShaderGraphProgram); the values follow.
struct GraphLayerBlock {
  float layer[4];
  float tint[4];
  float source[4];
  int32_t textures[4];
};
static_assert(sizeof(GraphLayerBlock) == 64,
              "GraphLayerBlock must be 64 bytes");

} // namespace

PhGraphMaterial2d::PhGraphMaterial2d(
    std::shared_ptr<const PhShaderGraphProgram> program,
    std::shared_ptr<const Given> given)
    : _program(std::move(program)),
      _given(given ? std::move(given) : std::make_shared<const Given>()),
      _fragment(_program->shader + ".frag.spv") {}

void PhGraphMaterial2d::prepare(const PhShaderGraphProgram &program) {
  const PhGraphMaterial2d material(
      std::make_shared<const PhShaderGraphProgram>(program));
  // Which canvases will show it, and blended how, is not known here.
  for (const PhGpuTextureFormat format :
       {phSignalTargetFormat(), PhGpuTextureFormat::RGBA16F}) {
    for (const PhBlendMode2d blend :
         {PhBlendMode2d::Normal, PhBlendMode2d::Additive,
          PhBlendMode2d::Multiply})
      PhShapeRenderer2d::prepare(material, PhVertexLayout2d::PosUV, blend,
                                 format);
    // As an effect of a whole canvas (PhCanvasEffectLayerComponent).
    PhShapeRenderer2d::prepare(material, PhVertexLayout2d::PosUV,
                               PhBlendMode2d::Normal, format,
                               PhGpuSampleCount::Count1);
  }
  PhGraphPasses::prepare(program);
}

void PhGraphMaterial2d::drop(const std::string &shader) {
  // Whether it was a pass's is not known here.
  PhShapeRenderer2d::dropShader(shader);
  PhGraphPasses::drop(shader);
}

const char *PhGraphMaterial2d::shaderKey() const {
  return _program->shader.c_str();
}

const char *PhGraphMaterial2d::vertShaderPath() const {
  return "exe://shader/sprite.vert.spv";
}

bool PhGraphMaterial2d::usesTexture() const { return _program->reads.picture; }

bool PhGraphMaterial2d::showsSourceTexture() const {
  return _program->usesPicture;
}

std::shared_ptr<PhTextureResource>
PhGraphMaterial2d::texture(size_t index) const {
  return _given->texture(_program->textures[index]);
}

std::vector<std::array<float, 4>> PhGraphMaterial2d::values() const {
  return _given->valuesFor(*_program);
}

std::vector<PhMaterial2d::ExtraTexture>
PhGraphMaterial2d::extraTextures() const {
  std::vector<ExtraTexture> extra;
  extra.reserve(_program->reads.count());
  // Alive as long as _given is.
  for (const size_t index : _program->reads.textures)
    extra.push_back({.texture = texture(index).get()});
  for (const size_t index : _program->reads.passes)
    extra.push_back({.required = true,
                     .drawn = passes ? passes->texture(index) : nullptr,
                     .drawnSampler = passes ? passes->sampler() : nullptr});
  for (const size_t index : _program->reads.previous)
    extra.push_back({.required = true,
                     .drawn = passes ? passes->previous(index) : nullptr,
                     .drawnSampler = passes ? passes->sampler() : nullptr});
  for (const size_t index : _program->reads.histories)
    extra.push_back({.required = true,
                     .drawn = passes ? passes->history(index) : nullptr,
                     .drawnSampler = passes ? passes->sampler() : nullptr});
  return extra;
}

PhByteArray PhGraphMaterial2d::fragmentUniform(float opacity, bool hasTexture,
                                               const PhColor &tint) const {
  return block(_program->reads, opacity, hasTexture, tint, passes);
}

PhByteArray PhGraphMaterial2d::block(const PhShaderGraphReads &reads,
                                     float opacity, bool hasPicture,
                                     const PhColor &tint,
                                     const PhGraphPasses *drawnBy) const {
  GraphLayerBlock head{};
  head.layer[0] = size.x();
  head.layer[1] = size.y();
  head.layer[2] = static_cast<float>(frameTime);
  head.layer[3] = PhShaderGraphInputs::shaderTime(time);
  head.tint[0] = tint.r;
  head.tint[1] = tint.g;
  head.tint[2] = tint.b;
  head.tint[3] = tint.a * opacity;
  // As PhShapeRenderer2d has it: flipped first, then squeezed into the part
  // shown. Of no part at all there is no way back, nor anything to see.
  const float width = source.width() != 0.0f ? source.width() : 1.0f;
  const float height = source.height() != 0.0f ? source.height() : 1.0f;
  head.source[0] = flipHorizontal ? source.x() + width : source.x();
  head.source[1] = flipVertical ? source.y() + height : source.y();
  head.source[2] = flipHorizontal ? -width : width;
  head.source[3] = flipVertical ? -height : height;
  for (size_t slot = 0; slot < reads.textures.size(); ++slot) {
    const auto held = this->texture(reads.textures[slot]);
    // White otherwise (PhShapeRenderer2d), which is neither of the others.
    const PhGpuTexture *gpu = held ? held->gpuTexture() : nullptr;
    if (!gpu || !gpu->isValid())
      continue;
    const int32_t bit = 1 << slot;
    head.textures[0] |= bit;
    if (phHoldsLinearLight(gpu->format()))
      head.textures[1] |= bit;
    if (held->isPremultiplied())
      head.textures[2] |= bit;
  }
  head.textures[3] =
      (hasPicture ? 1 : 0) | (pictureLinear && !reads.picture ? 2 : 0);

  const auto given = values();
  const size_t valueBytes = given.size() * sizeof(given[0]);
  std::vector<float> frames;
  for (const size_t index : reads.histories)
    if (drawnBy)
      drawnBy->describeHistory(index, frames);
  frames.resize(reads.histories.size() * PhShaderGraphHistory::Rows * 4);
  if (_program->tellsFrame) {
    if (drawnBy)
      drawnBy->describeFrame(size, frames);
    else
      frames.resize(frames.size() + PhShaderGraphProgram::FrameRows * 4);
  }
  const size_t frameBytes = frames.size() * sizeof(float);
  std::vector<uint8_t> block(sizeof(head) + valueBytes + frameBytes);
  std::memcpy(block.data(), &head, sizeof(head));
  if (valueBytes > 0)
    std::memcpy(block.data() + sizeof(head), given.data(), valueBytes);
  if (frameBytes > 0)
    std::memcpy(block.data() + sizeof(head) + valueBytes, frames.data(),
                frameBytes);
  return PhByteArray(block.data(), block.size());
}
