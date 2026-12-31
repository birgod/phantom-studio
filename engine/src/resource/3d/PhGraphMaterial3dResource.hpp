#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhShaderGraphResource;

// A material drawn with a shader graph (PhShaderGraphResource): the graph says
// how the surface looks, the material what the graph leaves open -- the values
// and the textures it names. Many materials share a graph, and its shader.
//
// Changing a value is only that: nothing is compiled for it. Until the graph
// has a shader it draws in a flat placeholder colour.
class PH_API PhGraphMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Textures = PhShaderGraphInputs::Textures;
  using Luts = PhShaderGraphInputs::Luts;

  PhGraphMaterial3dResource();
  ~PhGraphMaterial3dResource() override;

  PhGraphMaterial3dResource(const PhGraphMaterial3dResource &) = delete;
  PhGraphMaterial3dResource &
  operator=(const PhGraphMaterial3dResource &) = delete;

  PhRef<PhShaderGraphResource> graph() const;
  void setGraph(PhRef<PhShaderGraphResource> graph);

  // By the names the graph gives them: a number, or a list of them for a
  // vector or a colour. One left out has the graph's own default, and one the
  // graph no longer has is kept, for when it does again.
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);

  // The graph's textures by name, the ones not chosen among them as null.
  Textures textures() const;
  void setTextures(const Textures &textures);
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);
  // Likewise its colour lookup tables.
  Luts luts() const;
  void setLuts(const Luts &luts);
  void setLut(const std::string &name, std::shared_ptr<PhColorLutResource> lut);
  bool hasLuts() const;

  // What `values` can hold (PhShaderGraphResource::parameters).
  PhVariant parameters() const;

  // Looks as `other` does, but for `values`, which are laid over its own: a
  // copy for one place it is drawn in. To be asked for again whenever one of
  // them may have changed, which costs nothing if none has. True when the
  // graph, the values or the textures of `other` are others than the last time.
  bool drawAs(const PhGraphMaterial3dResource &other, const PhVariant &values);

  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  // Also for a graph that reads the clock: it moves though nothing else does.
  bool hasLiveTexture() const override;
  void updateTextures() override;
  std::unique_ptr<const PhVertexOffset>
  vertexOffset(double time) const override;
  float vertexReach() const override;
  bool staysOnMesh() const override;
  std::unique_ptr<const PhCutoutShader>
  cutoutShader(double time) const override;
  std::unique_ptr<const PhCutoutShader>
  shareShader(double time, const ShareOf &of) const override;
  bool isTransparent() const override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  bool scattersLight() const override;

protected:
  void beginDraw() override;
  bool takesSecondTexCoords() const override;
  const char *fragmentShaderName() const override;
  bool endsBlended() const override { return true; }
  const char *vertexShaderName() const override;
  bool movesVertices() const override;
  uint32_t vertexUniformBufferCount() const override;
  uint32_t vertexSamplerCount() const override;
  void bindVertexParameters(PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx) override;
  uint32_t fragmentSamplerCount() const override;
  bool usesLighting() const override;
  bool usesEnvironment() const override { return usesLighting(); }
  uint32_t environmentSamplerSlot() const override;
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;

private:
  // What of it is there by its opacity; null where all of it is.
  std::unique_ptr<PhCutoutShader> opacityShader(double time) const;
  // PhShaderGraphProgram's b0.
  std::vector<uint8_t> blockOf(const PhShaderGraphProgram &program,
                               const PhShaderGraphInputs::Given &given,
                               const PhVector3f &camera, double time,
                               float facing = 0.0f) const;
};
