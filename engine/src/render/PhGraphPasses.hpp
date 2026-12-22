#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGraphMaterial2d;
struct PhShaderGraphProgram;

// The pictures a layer's graph draws before the layer
// (PhShaderGraphProgram::passes), each a shader over the whole of it, read by
// the ones after it and by the layer's own.
//
// Holds the textures of one layer. One that nothing reads any more is drawn
// into again by a later pass, so a long chain takes no more of them than are
// read at once. The pipelines are shared by the process.
class PH_API PhGraphPasses {
public:
  // The picture the layer shows; none is one that is not there.
  struct Picture {
    PhGpuTexture *texture = nullptr;
    PhGpuSampler *sampler = nullptr;
    bool premultiplied = false; // PhTextureResource::isPremultiplied
  };

  PhGraphPasses();
  ~PhGraphPasses();

  PhGraphPasses(const PhGraphPasses &) = delete;
  PhGraphPasses &operator=(const PhGraphPasses &) = delete;

  // Draws every pass of `material`'s program, for a layer as `material` says
  // it is. Opens render passes, so call it outside one. False when one could
  // not be drawn; there are no textures then.
  bool render(PhGpuCommandBuffer &cb, const PhGraphMaterial2d &material,
              const Picture &picture);

  // What pass `index` came to; null until it is drawn. Valid until the next
  // render().
  PhGpuTexture *texture(size_t index) const;
  // What it is read with: smooth, and past its edge the edge goes on.
  PhGpuSampler *sampler() const;
  // How many textures the passes share.
  size_t textureCount() const;

  // Makes the pipelines the passes are drawn with (PhShapeRenderer2d::prepare).
  static bool prepare(const PhShaderGraphProgram &program);
  // Lets go of what was made of a pass's shader
  // (PhShapeRenderer2d::dropShader).
  static void drop(const std::string &shader);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
