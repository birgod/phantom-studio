#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhTextureResource;
class PhGpuPipeline;
class PhGpuShader;

// Material that lets the user specify arbitrary SPIR-V shaders.
// Vertex uniform slot 0: TransformBlock { mat4 mvp; }
// Additional uniforms and samplers are user-managed via the parameter API.
class PH_API PhShaderMaterial3dResource : public PhMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhShaderMaterial3dResource();
  ~PhShaderMaterial3dResource() override;

  PhShaderMaterial3dResource(const PhShaderMaterial3dResource &) = delete;
  PhShaderMaterial3dResource &
  operator=(const PhShaderMaterial3dResource &) = delete;

  // Load SPIR-V shaders and create the graphics pipeline.
  // vertSamplerCount / fragSamplerCount: number of sampler slots declared in
  // each stage. fragUniformCount: number of fragment uniform buffer slots.
  bool loadShader(const std::string &vertSpvPath,
                  const std::string &fragSpvPath, uint32_t fragSamplerCount = 1,
                  uint32_t fragUniformCount = 0);

  // Named texture parameters (bound in declaration order at fragment sampler
  // slots)
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);
  std::shared_ptr<PhTextureResource> getTexture(const std::string &name) const;

  // Full texture table + binding order, exposed for reflection-driven
  // serialization (textures as resource references) and inspection. The map
  // carries name -> texture; the order list preserves sampler slot assignment.
  const std::unordered_map<std::string, std::shared_ptr<PhTextureResource>> &
  getTextures() const;
  void setTextures(
      const std::unordered_map<std::string, std::shared_ptr<PhTextureResource>>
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

  // PhMaterial3dResource interface
  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  bool hasLiveTexture() const override;
  void updateTextures() override;

protected:
  // Bind the pipeline for a pass of this many samples (called from bind()),
  // building it the first time that count is drawn with.
  bool bindPipeline(PhGpuCommandBuffer &cb,
                    PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1);
  // Bind fragment sampler at slot, identified by insertion-order index
  void bindTextureSlot(PhGpuCommandBuffer &cb, uint32_t slot,
                       const std::string &name);

private:
  PhGpuPipeline *ensurePipeline(PhGpuSampleCount sampleCount);
};
