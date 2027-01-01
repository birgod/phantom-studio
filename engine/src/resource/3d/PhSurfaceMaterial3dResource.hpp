#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"

#include <cstddef>
#include <memory>
#include <span>
#include <string>

class PhTextureResource;
class PhGpuCommandBuffer;
struct PhMeshPlacements;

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
  bool doubleSided() const;
  void setDoubleSided(bool v);

  // Blend with what is behind, drawn in the transparent pass with depth writes
  // off. Importers set it for a base colour whose alpha is below one.
  bool transparent() const;
  void setTransparent(bool v);
  // Its light is added to what is behind, by its opacity: a glow, which hides
  // nothing. Drawn in the transparent pass whatever `transparent` says.
  bool additive() const;
  void setAdditive(bool v);
  // How its light and what is behind come together, whatever the two above say.
  // Normal: as they do. Multiply: white leaves what is behind as it is, black
  // makes it black. Screen: black leaves it, white makes it white. Its opacity
  // says how much of that there is. Drawn in the transparent pass.
  enum class BlendMode { Normal, Multiply, Screen };
  BlendMode blendMode() const;
  void setBlendMode(BlendMode mode);
  // Whether what it mirrors fades with its opacity, as OpenPBR's
  // geometry_opacity has it. Off, only what is below does: a pane of glass, the
  // clear part of a sticker. Not of what is multiplied or screened.
  bool opacityAffectsSpecular() const;
  void setOpacityAffectsSpecular(bool v);
  // Which of its layers show where one that blends lies over itself. All: every
  // one, in the order of its triangles. Nearest: only the one in front.
  // BackThenFront: those that face away, and over them the others, which is
  // right for what is round; one that is not double sided has only these.
  enum class TransparentFaces { All, Nearest, BackThenFront };
  TransparentFaces transparentFaces() const;
  void setTransparentFaces(TransparentFaces faces);

  bool isTransparent() const override {
    return transparent() || additive() || blendMode() != BlendMode::Normal;
  }
  // By its opacity it takes the place of what is behind, in place of adding to
  // it, multiplying it or screening it.
  bool coversWhatIsBehind() const {
    return !additive() && blendMode() == BlendMode::Normal;
  }

  // Below this opacity a fragment is not drawn at all: a cutout (glTF's
  // MASK), drawn in the opaque pass and writing depth, so the hair behind a
  // face stays behind it. 0 cuts nothing.
  float alphaCutoff() const;
  void setAlphaCutoff(float cutoff);
  // Where the view takes several samples of a pixel (multisampling), the cutoff
  // is held against each: a cutout's edges are as smooth as those of a mesh.
  bool smoothCutout() const;
  void setSmoothCutout(bool v);
  // Of one that is seen through: its shadow is as dark as it is opaque, and not
  // as if it were solid.
  bool translucentShadow() const override;
  void setTranslucentShadow(bool v);
  // The cutoff, over what alphaSource says.
  std::optional<ShadowCutout> shadowCutout() const override;
  // With the engine's own vertex shader it does.
  bool staysOnMesh() const override;
  // With no cutoff, and drawn by a shader of the engine's own.
  bool isSolid() const override;
  // Likewise. Light it adds counts as far as its opacity lets it.
  std::optional<Share> share() const override;

  // All that is said above, as `other` has it.
  void takeSurface(const PhSurfaceMaterial3dResource &other);

  int turns(const PhMaterialRenderContext &ctx) const override;
  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  bool bindInstanced(PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
                     std::span<const PhMatrix4f> modelMatrices);

  // After a bind() that was true, with nothing bound since: for another mesh
  // of the same view, topology and winding (PhMaterialRenderContext::mirrored)
  // that has second texture coordinates where the one before had them. Only
  // what is that mesh's own is given anew, not the pipeline, the textures and
  // the lights.
  void bindNext(PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx);
  // The same after a bindInstanced().
  void bindNextInstanced(PhGpuCommandBuffer &cb,
                         const PhMaterialRenderContext &ctx,
                         std::span<const PhMatrix4f> modelMatrices);

  static constexpr size_t MaxInstancesPerDraw = 32;

  // For one instanced draw of as many as there are placements. Their colours
  // multiply the mesh's own, for the materials that show those. False for one
  // with a vertex shader of its own, which knows of no placements (an offset's
  // does: movesVertices).
  bool bindPlaced(PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
                  const PhMeshPlacements &placements);

  // Lets go of every pipeline made with the shader `name` (as
  // fragmentShaderName() or vertexShaderName() says it), for one replaced while
  // the program runs: the built-in ones are few and stay. Materials still
  // drawing with it make theirs again. Takes the GPU lock.
  static void dropShader(const std::string &name);
  // What stands in for a texture that is absent or not resident yet: one white
  // pixel. Null without a GPU. Under the GPU lock.
  static std::shared_ptr<PhTextureResource> whiteTexture();

  // Bind `texture` at fragment sampler `slot`, falling back to the shared white
  // texture when it is absent or not resident yet. Public for a material
  // drawn with another's parameters (an outline pass binding its surface's).
  void bindTexture(PhGpuCommandBuffer &cb, uint32_t slot,
                   const std::shared_ptr<PhTextureResource> &texture) const;
  // Whether what bindTexture binds for `texture` holds linear light (a float
  // texture, phHoldsLinearLight) rather than a picture authored for display.
  bool
  bindsLinearLight(const std::shared_ptr<PhTextureResource> &texture) const;
  // How the shaders are told of a map of emission: 0 none, 1 a picture, 2
  // linear light.
  int emissionMapFlag(const std::shared_ptr<PhTextureResource> &texture) const;
  // The same, for the vertex stage.
  void
  bindVertexTexture(PhGpuCommandBuffer &cb, uint32_t slot,
                    const std::shared_ptr<PhTextureResource> &texture) const;

protected:
  // A uniform block as it is pushed.
  template <typename Block>
  static std::span<const uint8_t> bytesOf(const Block &block) {
    return {reinterpret_cast<const uint8_t *>(&block), sizeof(block)};
  }

  // First in every draw, under the GPU lock: for a material whose shader can
  // change, to settle on the one this draw is made with. What it is asked
  // next (fragmentShaderName() on) has to agree until the draw is made.
  virtual void beginDraw() {}
  // Fragment shader this material draws with, without its stage and
  // extension: "surface_pbr" loads exe://shader/surface_pbr.frag.spv; a name
  // with a scheme is a path of its own ("plugin://VRM/shaders/mtoon" loads
  // its mtoon.frag.spv).
  virtual const char *fragmentShaderName() const = 0;
  // The vertex shader, named the same way: the engine's "surface" unless a
  // material moves its vertices itself (an inverted-hull outline). Its
  // instanced twin is the same name with "_instanced".
  virtual const char *vertexShaderName() const { return "surface"; }
  // The same with the model matrix among its outputs.
  static constexpr const char *kObjectVertexShader = "surface_object";
  // It is that of a PhVertexOffset: there is the instanced twin, which draws a
  // single one as well, and one with "_placed".
  virtual bool movesVertices() const { return false; }
  // What the vertex shader declares beyond the transform block at slot 0.
  virtual uint32_t vertexUniformBufferCount() const { return 1; }
  virtual uint32_t vertexSamplerCount() const { return 0; }
  // Not 0: it makes its vertices itself, a strip of triangles for each
  // instance, from as many storage buffers as this, which whoever draws binds.
  // It has no mesh and no twins.
  virtual uint32_t vertexStorageBufferCount() const { return 0; }
  // Push the vertex parameters (slot 1 on) and bind the vertex textures.
  virtual void bindVertexParameters(PhGpuCommandBuffer & /*cb*/,
                                    const PhMaterialRenderContext & /*ctx*/) {}
  // Culls the faces towards the camera instead of those away: an outline
  // drawn as the mesh pushed out, inside out.
  virtual bool cullsFrontFaces() const { return false; }
  // Writes depth though it blends, so its own far side does not show
  // through its near (hair drawn see-through); others behind it in the same
  // pass are then hidden too.
  virtual bool writesDepthWhenTransparent() const { return false; }
  // Its shader ends in blended.hlsli's phBlended, and so can be laid over what
  // is behind in all the ways there are.
  virtual bool endsBlended() const { return false; }
  // Whether a map of it lies by the second texture coordinates
  // (PhUvPlacement::uvSet). Where the mesh has them, it is then drawn with the
  // forms of the surface shaders that have PH_SURFACE_UV2.
  virtual bool readsSecondTexCoords() const { return false; }
  // Or its own vertex shader always takes them (phTakeSecondTexCoords): there
  // are its twins with "_instanced" and "_placed", and no other forms.
  virtual bool takesSecondTexCoords() const { return false; }

  // Where its opacity comes from (ShadowCutout less the cutoff): its base
  // colour's alpha and map. None: no shadow has holes.
  virtual std::optional<ShadowCutout> alphaSource() const {
    return std::nullopt;
  }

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
  // Its own fragment shader is what finds where the surface is, so none can
  // stand in for it in PhShadingMode::Solid.
  virtual bool findsItsShape() const { return false; }
  // Sampler slots the fragment shader declares. Must match its registers.
  virtual uint32_t fragmentSamplerCount() const = 0;
  // Whether the fragment shader includes lighting.hlsli, so the base binds the
  // scene light block at slot 1 and reserves the uniform buffer for it.
  virtual bool usesLighting() const { return false; }
  // Whether it declares the fog's block, the last. One that is lit has to say:
  // for Metal the buffer of the lights comes after as many as there are.
  virtual bool usesFog() const { return true; }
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

private:
  // Where the vertex shader has its matrices from: the uniform block, for one
  // or for a few, or a buffer.
  enum class Placing { One, Instanced, Placed };
  // What a draw is for: all it shows, or one of its turns.
  enum class Step { Whole, Depth, Nearest, Back, Front };
  // How it comes together with what is behind. The numbers are blended.hlsli's,
  // but for the last, which is 0 there too.
  enum class Laying {
    Over = 0,
    Depth = 1,
    Multiply,
    Screen,
    Mirrors,
    Whole,
    Added
  };

  Step stepOf(const PhMaterialRenderContext &ctx) const;
  Laying layingOf(const PhMaterialRenderContext &ctx) const;
  const char *shaderNameFor(const PhMaterialRenderContext &ctx) const;
  bool ensurePipeline(Placing placing, const PhMaterialRenderContext &ctx);
  // False where the pipeline, the lights and the fog of `ctx.after` serve.
  bool bindPipeline(PhGpuCommandBuffer &cb, Placing placing,
                    const PhMaterialRenderContext &ctx);
  void pushTransform(PhGpuCommandBuffer &cb,
                     const PhMaterialRenderContext &ctx) const;
  static void pushInstances(PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx,
                            std::span<const PhMatrix4f> modelMatrices);
  // Bind whichever parameter block the mode's shader expects.
  void bindParametersForMode(PhGpuCommandBuffer &cb,
                             const PhMaterialRenderContext &ctx);
};
