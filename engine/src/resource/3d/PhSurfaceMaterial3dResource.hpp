#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"

#include <cstddef>
#include <memory>
#include <span>

class PhTextureResource;
class PhGpuCommandBuffer;

// Shared base for the materials drawn with a built-in surface shader (unlit /
// lit / PBR). It owns everything those three answer identically:
//
//   - the process-wide pipeline cache, keyed by what actually changes a
//     pipeline, so a scene of 52 textured cards binds one pipeline object
//   - the shared white fallback texture bound wherever a map is absent
//   - the mesh vertex layout
//   - the transform block, including the instanced form
//   - the scene lighting block at fragment slot 1
//
// A subclass says which shader it draws with and pushes its own parameters.
// Before this existed only the PBR material had a pipeline cache; the unlit one
// built a pipeline and a fallback texture per material.
class PH_API PhSurfaceMaterial3dResource : public PhMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSurfaceMaterial3dResource();
  ~PhSurfaceMaterial3dResource() override;

  PhSurfaceMaterial3dResource(const PhSurfaceMaterial3dResource &) = delete;
  PhSurfaceMaterial3dResource &
  operator=(const PhSurfaceMaterial3dResource &) = delete;

  // Render both faces. Default true keeps open meshes with no fixed winding
  // visible from either side; a closed mesh can opt into back-face culling so
  // its far side stops showing through.
  bool getDoubleSided() const;
  void setDoubleSided(bool v);

  // Blend with what is behind, drawn in the transparent pass with depth writes
  // off. Importers set it for a base colour whose alpha is below one.
  bool getTransparent() const;
  void setTransparent(bool v);
  bool isTransparent() const override { return getTransparent(); }

  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  bool bindInstanced(PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
                     std::span<const PhMatrix4f> modelMatrices);

  static constexpr size_t MaxInstancesPerDraw = 32;

protected:
  // Fragment shader this material draws with, without path or extension:
  // "surface_pbr" loads exe://shader/surface_pbr.frag.spv. The vertex stage is
  // shared, so only the fragment name varies.
  virtual const char *fragmentShaderName() const = 0;

  // What this material draws with in PhShadingMode::Simple, when that is not
  // its own shader. A material already as cheap as the simple view asks for
  // answers with itself, which is the default.
  virtual const char *simpleFragmentShaderName() const {
    return fragmentShaderName();
  }
  // Push the parameters that simpleFragmentShaderName()'s block expects.
  // Overridden alongside it, and only called when the two differ.
  virtual void bindSimpleParameters(PhGpuCommandBuffer &cb,
                                    const PhMaterialRenderContext &ctx) {
    bindParameters(cb, ctx);
  }
  // Sampler slots the fragment shader declares. Must match its registers.
  virtual uint32_t fragmentSamplerCount() const = 0;
  // Whether the fragment shader includes lighting.hlsli, so the base binds the
  // scene light block at slot 1 and reserves the uniform buffer for it.
  virtual bool usesLighting() const { return false; }
  // Whether the fragment shader reads the prefiltered environment. The base
  // binds it at the two sampler slots after the material's own, so a subclass
  // that says yes counts them in fragmentSamplerCount().
  virtual bool usesEnvironment() const { return false; }
  // First of the two environment sampler slots. Only consulted when
  // usesEnvironment() is true.
  virtual uint32_t environmentSamplerSlot() const { return 0; }

  // Push the per-draw parameter block to fragment slot 0 and bind the textures.
  // Called after the pipeline and the transform block are already bound.
  virtual void bindParameters(PhGpuCommandBuffer &cb,
                              const PhMaterialRenderContext &ctx) = 0;

  // Push the scene light block at fragment slot 1, and bind the prefiltered
  // environment when this material reads one.
  void bindSceneLighting(PhGpuCommandBuffer &cb,
                         const PhMaterialRenderContext &ctx);

  // Bind `texture` at fragment sampler `slot`, falling back to the shared white
  // texture when it is absent or not resident yet.
  void bindTexture(PhGpuCommandBuffer &cb, uint32_t slot,
                   const std::shared_ptr<PhTextureResource> &texture) const;

  // Drops the pipeline this material points at, so the next draw rebuilds it.
  // Call when a property that is part of the pipeline key changes.
  void invalidatePipeline();

private:
  const char *shaderNameFor(const PhMaterialRenderContext &ctx) const;
  bool ensurePipeline(bool instanced, const PhMaterialRenderContext &ctx);
  // Bind whichever parameter block the mode's shader expects.
  void bindParametersForMode(PhGpuCommandBuffer &cb,
                             const PhMaterialRenderContext &ctx);
};
