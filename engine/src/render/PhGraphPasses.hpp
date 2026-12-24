#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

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
// read at once. A pass that is read a frame later (PhShaderGraphPass::kept) has
// two of its own, drawn into in turn, and one that is read any while later
// (PhShaderGraphHistory) an array with a copy of each frame. The pipelines are
// shared by the process.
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
  //
  // `nextFrame`: what was drawn last is the frame before this one. Otherwise it
  // is that frame drawn again, and the one before it stays what it was.
  bool render(PhGpuCommandBuffer &cb, const PhGraphMaterial2d &material,
              const Picture &picture, bool nextFrame);
  // There is no frame before the next one.
  void forget();

  // What pass `index` came to; null until it is drawn. Valid until the next
  // render().
  PhGpuTexture *texture(size_t index) const;
  // The same as it was a frame earlier, for a pass that is kept: nothing, and
  // see-through, when there was none, or one of another size or graph.
  PhGpuTexture *previous(size_t index) const;
  // The frames of the program's history `index`, a layer each: those before the
  // one that is drawn, never that one. So the picture may be made of them.
  PhGpuTexture *history(size_t index) const;
  // Adds what a shader is told of it (PhShaderGraphHistory::Rows). None of its
  // frames at first, nor when there is no memory for it.
  void describeHistory(size_t index, std::vector<float> &rows) const;
  // Adds what a shader of a program that asks for it is told of the frame
  // (PhShaderGraphProgram::tellsFrame): of the pass that is being drawn, or of
  // the layer itself, `layer` large, when none is.
  void describeFrame(const PhVector2f &layer, std::vector<float> &rows) const;
  // What they are read with: smooth, and past its edge the edge goes on.
  PhGpuSampler *sampler() const;
  // How many textures the passes take.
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
