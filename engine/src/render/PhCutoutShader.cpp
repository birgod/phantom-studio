#include "render/PhCutoutShader.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "resource/texture/PhTextureResource.hpp"

bool PhCutoutShader::load(PhGpuShader &shader, bool placed) const {
  shader.setFragmentUniformBufferCount(1);
  shader.setFragmentSamplerCount(static_cast<uint32_t>(textures.size()));
  return vertices.load(shader, placed) &&
         shader.loadFragmentBytecodeFromFile(this->shader + ".frag.spv");
}

void PhCutoutShader::bind(PhGpuCommandBuffer &commands) const {
  commands.pushFragmentUniformData(
      0, PhByteArray(parameters.data(), parameters.size()));
  for (size_t slot = 0; slot < textures.size(); ++slot)
    if (const auto texture = PhVertexOffset::bound(textures[slot]))
      commands.bindFragmentSampler(static_cast<uint32_t>(slot),
                                   *texture->gpuTexture(),
                                   *texture->gpuSampler());
}

void PhCutoutShader::combine(uint64_t &signature) const {
  vertices.combine(signature);
  PhVertexOffset::combine(signature, shader, parameters, textures);
}
