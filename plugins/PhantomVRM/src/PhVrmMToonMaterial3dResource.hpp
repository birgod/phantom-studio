#pragma once

#include <core/PhColor.hpp>
#include <core/PhRef.hpp>
#include <core/PhSnapshot.hpp>
#include <math/PhVector.hpp>
#include <resource/3d/PhSurfaceMaterial3dResource.hpp>
#include "PhVrmModel.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

class PhTextureResource;

// A property's name as a template argument, so a setter made from a template
// can still say what it changed.
template <size_t N> struct PhVrmPropertyName {
  char value[N];
  constexpr PhVrmPropertyName(const char (&name)[N]) {
    for (size_t i = 0; i < N; ++i)
      value[i] = name[i];
  }
};

enum class PhVrmOutlineWidthMode : uint8_t {
  None,
  WorldCoordinates,
  ScreenCoordinates
};

// VRM's toon shading, MToon (VRMC_materials_mtoon 1.0), drawn with this
// plugin's shaders (plugin://VRM/shaders): each light steps the surface from
// its shade colour to its base colour, as sharply as shadingToony says; the
// light from everywhere is evened out; a rim and a matcap go on top. Its
// outline is drawn by a PhVrmMToonOutlineMaterial3dResource beside it, from
// these same parameters.
//
// Opacity is the surface material's own: transparent for a blend, alphaCutoff
// for a cutout, doubleSided.
class PhVrmMToonMaterial3dResource : public PhSurfaceMaterial3dResource {
public:
  struct Parameters {
    PhColor baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    PhRef<PhTextureResource> baseColorMap;
    PhColor shadeColor{0.0f, 0.0f, 0.0f, 1.0f};
    PhRef<PhTextureResource> shadeMultiplyMap;
    float shadingShift = 0.0f;
    PhRef<PhTextureResource> shadingShiftMap;
    float shadingShiftMapScale = 1.0f;
    float shadingToony = 0.9f;
    float giEqualization = 0.9f;
    PhRef<PhTextureResource> normalMap;
    float normalScale = 1.0f;
    PhColor emissionColor{0.0f, 0.0f, 0.0f, 1.0f};
    PhRef<PhTextureResource> emissionColorMap;
    PhColor matcapColor{1.0f, 1.0f, 1.0f, 1.0f};
    PhRef<PhTextureResource> matcapMap;
    PhColor rimColor{0.0f, 0.0f, 0.0f, 1.0f};
    PhRef<PhTextureResource> rimMultiplyMap;
    float rimLightingMix = 1.0f;
    float rimFresnelPower = 5.0f;
    float rimLift = 0.0f;
    PhVrmOutlineWidthMode outlineWidthMode = PhVrmOutlineWidthMode::None;
    float outlineWidth = 0.0f;
    PhRef<PhTextureResource> outlineWidthMap;
    PhColor outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    float outlineLightingMix = 1.0f;
    PhRef<PhTextureResource> uvAnimationMaskMap;
    float uvAnimationScrollX = 0.0f;
    float uvAnimationScrollY = 0.0f;
    float uvAnimationRotation = 0.0f;
    PhVector2f uvOffset = PhVector2f::Zero();
    PhVector2f uvScale = PhVector2f(1.0f, 1.0f);
  };

  PhVrmMToonMaterial3dResource();

  // As a VRM describes it, its textures found by glTF index: `material` made
  // so, or a new one.
  static std::shared_ptr<PhVrmMToonMaterial3dResource> fromVrm(
      const PhVrmMToon &mtoon,
      const std::function<std::shared_ptr<PhTextureResource>(int)> &textureOf,
      std::shared_ptr<PhVrmMToonMaterial3dResource> material = nullptr);

  // Another of the same, for one avatar alone (an expression tinting it).
  std::shared_ptr<PhVrmMToonMaterial3dResource> copy() const;

  const Parameters &parameters() const { return _parameters; }
  // Changes the parameters (`property` is the one reported changed), on the
  // engine's thread; the draws after see them.
  void edit(const std::function<void(Parameters &)> &change,
            const char *property);
  bool hasOutline() const;
  // Blended, yet writes depth: its own far side stays hidden behind its near.
  bool transparentWithZWrite() const { return _transparentWithZWrite; }
  void setTransparentWithZWrite(bool write);

  PhVrmOutlineWidthMode outlineWidthMode() const {
    return _parameters.outlineWidthMode;
  }
  void setOutlineWidthMode(PhVrmOutlineWidthMode mode) {
    edit([&](Parameters &p) { p.outlineWidthMode = mode; }, "outlineWidthMode");
  }

  // One map of the parameters, as reflection reads and writes it: a
  // reference is registered through member functions.
  template <PhRef<PhTextureResource> Parameters::*Map>
  PhRef<PhTextureResource> map() const {
    return _parameters.*Map;
  }
  template <PhRef<PhTextureResource> Parameters::*Map,
            PhVrmPropertyName Property>
  void setMap(PhRef<PhTextureResource> map) {
    edit([&](Parameters &p) { p.*Map = std::move(map); }, Property.value);
  }

  // Pushes what mtoon.frag reads -- of the surface or of its outline -- and
  // binds its maps, through `binder`, the material being drawn.
  void bindFor(PhSurfaceMaterial3dResource &binder, PhGpuCommandBuffer &cb,
               const PhMaterialRenderContext &ctx) const;
  // What the outline's vertex stage reads, likewise.
  void bindOutlineVertexFor(PhSurfaceMaterial3dResource &binder,
                            PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx) const;

  static constexpr uint32_t kSamplerCount = 13;
  static constexpr uint32_t kEnvironmentSlot = 8;

protected:
  bool endsBlended() const override { return true; }
  const char *fragmentShaderName() const override {
    return "plugin://VRM/shaders/mtoon";
  }
  uint32_t fragmentSamplerCount() const override { return kSamplerCount; }
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  uint32_t environmentSamplerSlot() const override { return kEnvironmentSlot; }
  bool writesDepthWhenTransparent() const override {
    return _transparentWithZWrite;
  }
  std::optional<ShadowCutout> alphaSource() const override;
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override {
    bindFor(*this, cb, ctx);
  }

private:
  Parameters _parameters;
  PhSnapshot<Parameters> _drawn;
  bool _transparentWithZWrite = false;
};

// The outline of a PhVrmMToonMaterial3dResource (`surface`): its mesh pushed
// out along the normals and drawn inside out, coloured as the surface's
// outline parameters say. A second material on the same mesh renderer; it
// draws nothing while the surface has no outline.
class PhVrmMToonOutlineMaterial3dResource : public PhSurfaceMaterial3dResource {
public:
  PhVrmMToonOutlineMaterial3dResource();

  PhRef<PhVrmMToonMaterial3dResource> surface() const;
  void setSurface(PhRef<PhVrmMToonMaterial3dResource> surface);

  bool isTransparent() const override;
  // Its surface's: an outline draws with what it outlines.
  int renderOrder() const override;
  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;

protected:
  bool endsBlended() const override { return true; }
  const char *fragmentShaderName() const override {
    return "plugin://VRM/shaders/mtoon_outline";
  }
  const char *vertexShaderName() const override {
    return "plugin://VRM/shaders/mtoon_outline";
  }
  uint32_t vertexUniformBufferCount() const override { return 2; }
  uint32_t vertexSamplerCount() const override { return 1; }
  bool cullsFrontFaces() const override { return true; }
  uint32_t fragmentSamplerCount() const override {
    return PhVrmMToonMaterial3dResource::kSamplerCount;
  }
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  uint32_t environmentSamplerSlot() const override {
    return PhVrmMToonMaterial3dResource::kEnvironmentSlot;
  }
  void bindVertexParameters(PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx) override;
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;

private:
  PhRef<PhVrmMToonMaterial3dResource> _surface;
};
