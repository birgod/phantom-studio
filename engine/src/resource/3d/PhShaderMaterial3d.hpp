#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMaterial3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhTexture;
class PhGpuPipeline;
class PhGpuShader;

// Material that lets the user specify arbitrary SPIR-V shaders.
// Vertex uniform slot 0: TransformBlock { mat4 mvp; }
// Additional uniforms and samplers are user-managed via the parameter API.
class PH_API PhShaderMaterial3d : public PhMaterial3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhShaderMaterial3d();
  ~PhShaderMaterial3d() override;

  PhShaderMaterial3d(const PhShaderMaterial3d &) = delete;
  PhShaderMaterial3d &operator=(const PhShaderMaterial3d &) = delete;

  // Load SPIR-V shaders and create the graphics pipeline.
  // vertSamplerCount / fragSamplerCount: number of sampler slots declared in
  // each stage. fragUniformCount: number of fragment uniform buffer slots.
  bool loadShader(const std::string &vertSpvPath,
                  const std::string &fragSpvPath, uint32_t fragSamplerCount = 1,
                  uint32_t fragUniformCount = 0);

  // Named texture parameters (bound in declaration order at fragment sampler
  // slots)
  void setTexture(const std::string &name, std::shared_ptr<PhTexture> texture);
  std::shared_ptr<PhTexture> getTexture(const std::string &name) const;

  // Full texture table + binding order, exposed for reflection-driven
  // serialization (textures as resource references) and inspection. The map
  // carries name -> texture; the order list preserves sampler slot assignment.
  const std::unordered_map<std::string, std::shared_ptr<PhTexture>> &
  getTextures() const;
  void
  setTextures(const std::unordered_map<std::string, std::shared_ptr<PhTexture>>
                  &textures);
  const std::vector<std::string> &getTextureOrder() const;
  void setTextureOrder(const std::vector<std::string> &order);

  // Named scalar/vector/color parameters (user pushes them manually via bind
  // override)
  void setFloat(const std::string &name, float value);
  float getFloat(const std::string &name) const;
  void setVector(const std::string &name, const PhVector4f &value);
  PhVector4f getVector(const std::string &name) const;
  void setColor(const std::string &name, const PhColor &value);
  PhColor getColor(const std::string &name) const;

  // PhMaterial3d interface
  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  void bindSubmesh(PhGpuCommandBuffer &cb) override;

protected:
  // Bind the pipeline (called from bind())
  bool bindPipeline(PhGpuCommandBuffer &cb);
  // Bind fragment sampler at slot, identified by insertion-order index
  void bindTextureSlot(PhGpuCommandBuffer &cb, uint32_t slot,
                       const std::string &name);
};
