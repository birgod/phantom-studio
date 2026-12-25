#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhVertexOffset.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuShader;
class PhTextureResource;

// The holes a material has by a shader of its own (a shader graph's opacity),
// for whoever draws the shape of the mesh it is on into a depth map. Where it
// is one that moves the vertices, they are cut as they moved.
struct PH_API PhCutoutShader {
  // PhShaderGraphCutout::shader.
  std::string shader;
  PhVertexOffset vertices;
  // Its block at slot 0.
  std::vector<uint8_t> parameters;
  // What it reads, in order; white where there is none.
  std::vector<std::shared_ptr<PhTextureResource>> textures;

  // Of a pipeline's shader, both halves.
  bool load(PhGpuShader &shader, bool placed) const;
  // With a pipeline made with it bound: all its fragment half reads. `vertices`
  // is bound apart.
  void bind(PhGpuCommandBuffer &commands) const;
  // Into a signature of what is drawn: what changes where the holes are.
  void combine(uint64_t &signature) const;
};
