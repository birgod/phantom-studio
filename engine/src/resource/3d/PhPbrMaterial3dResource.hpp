#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "core/PhUvPlacement.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <memory>
#include <vector>

class PhTextureResource;

// Physically-based material following OpenPBR, in both the shading model and
// the parameter names: `base_metalness` is `baseMetalness`, `specular_ior` is
// `specularIor`. The engine spells members in camelCase, so the
// specification's snake_case names transliterate rather than appear verbatim,
// but the vocabulary and the meaning are OpenPBR's.
//
// What OpenPBR does not define, the engine names in OpenPBR's own vocabulary:
// ambient occlusion is `geometryOcclusion`, in the `geometry_*` family, because
// it describes the surface's geometry rather than its substance.
//
// So is `geometryThickness`, how far light goes inside a surface that lets it
// pass: the specification finds that out by following it. And
// `subsurfaceTranslucency`, whether light that goes into something thick comes
// through it, which there it always does. `specularRetroreflection` is
// MaterialX's, which has it for a lobe and not for this surface.
//
// Not implemented: base weight and what transmission scatters. Adding one is
// adding a parameter and a lobe, not a rename.
class PH_API PhPbrMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPbrMaterial3dResource();
  ~PhPbrMaterial3dResource() override;

  PhPbrMaterial3dResource(const PhPbrMaterial3dResource &) = delete;
  PhPbrMaterial3dResource &operator=(const PhPbrMaterial3dResource &) = delete;

  // The one every project has, called "Plain": as a new material is, white.
  // The engine publishes it as it starts, under an id that never changes, so a
  // scene drawn with it finds it again wherever it is opened. No file is
  // behind it and everything drawn with it shares it, so it is there to be
  // replaced, not to be edited. Null where no engine runs.
  static std::shared_ptr<PhPbrMaterial3dResource> plain();

  // Base layer (OpenPBR base_*)
  PhColor baseColor() const;
  void setBaseColor(const PhColor &color);
  float baseMetalness() const;
  void setBaseMetalness(float v);
  // Roughness of the diffuse lobe itself. Zero is Lambert; higher values add
  // the flat, dusty retroreflection of clay or unfinished plaster.
  float baseDiffuseRoughness() const;
  void setBaseDiffuseRoughness(float v);

  // Specular lobe (OpenPBR specular_*). The index of refraction sets
  // normal-incidence reflectance (1.5 = common dielectric, 1.33 = water,
  // 2.4 = diamond); weight scales it and colour tints it. Metals reflect the
  // base colour instead: there weight scales all of it, and colour is that of
  // their edges.
  float specularRoughness() const;
  void setSpecularRoughness(float v);
  float specularWeight() const;
  void setSpecularWeight(float v);
  float specularIor() const;
  void setSpecularIor(float v);
  PhColor specularColor() const;
  void setSpecularColor(const PhColor &color);
  // How much smoother the surface is across its tangent than along it, which
  // draws highlights out along it: the scratches of brushed metal go across.
  // The tangent is the way the mesh's texture coordinates go to the right,
  // turned by the rotation (degrees, towards the texture's up); how the maps
  // lie does not turn it. OpenPBR has a `geometry_tangent` there.
  float specularRoughnessAnisotropy() const;
  void setSpecularRoughnessAnisotropy(float v);
  float geometryTangentRotation() const;
  void setGeometryTangentRotation(float degrees);
  // How much of what it mirrors goes back to where the light came from, and not
  // on: road signs, safety vests, marks on a stage. The coat's does not.
  float specularRetroreflection() const;
  void setSpecularRetroreflection(float v);

  // Coat layer (OpenPBR coat_*): a second smooth lobe over everything else,
  // attenuating what is below it. Car paint, lacquer, a wet surface. It does
  // not follow the normal map: with none of its own it is as smooth as the
  // mesh.
  float coatWeight() const;
  void setCoatWeight(float v);
  float coatRoughness() const;
  void setCoatRoughness(float v);
  float coatIor() const;
  void setCoatIor(float v);
  // How much of what light does that the coat throws back down at what is below
  // it is counted: that is darker and deeper in colour, as varnished wood. 1 is
  // as it is in nature, and OpenPBR's default; glTF has none.
  float coatDarkening() const;
  void setCoatDarkening(float v);
  // What it leaves of white light that goes through it to what is below and out
  // again, seen head on; at a slant there is more of it in the way. What the
  // coat itself mirrors stays white.
  PhColor coatColor() const;
  void setCoatColor(const PhColor &color);
  // As the two of the specular lobe, for what the coat mirrors: a brushed
  // lacquer. OpenPBR has a `geometry_coat_tangent` there.
  float coatRoughnessAnisotropy() const;
  void setCoatRoughnessAnisotropy(float v);
  float geometryCoatTangentRotation() const;
  void setGeometryCoatTangentRotation(float degrees);

  // Thin film (OpenPBR thin_film_*): a layer on what is below the coat about as
  // thin as light's waves are long, whose colours change with the angle. Soap,
  // oil on water, tempered steel. The thickness is in micrometres.
  float thinFilmWeight() const;
  void setThinFilmWeight(float v);
  float thinFilmThickness() const;
  void setThinFilmThickness(float v);
  float thinFilmIor() const;
  void setThinFilmIor(float v);

  // Fuzz (OpenPBR fuzz_*): the short fibres on top of everything, seen where
  // the surface turns away. Velvet, felt, dust.
  float fuzzWeight() const;
  void setFuzzWeight(float v);
  PhColor fuzzColor() const;
  void setFuzzColor(const PhColor &color);
  float fuzzRoughness() const;
  void setFuzzRoughness(float v);

  // Transmission (OpenPBR transmission_*): how much of what is not metal lets
  // light through, bent by the index of refraction and blurred by the
  // roughness: glass, water, ice. It is then drawn after the opaque things and
  // shows those alone, as the camera sees them: nothing else that is seen
  // through, and nothing outside the picture. It has no fuzz maps, and its
  // shadow is solid.
  float transmissionWeight() const;
  void setTransmissionWeight(float v);
  // What is left of white light that comes through: after so many metres
  // inside, or whatever way it goes at a depth of 0.
  PhColor transmissionColor() const;
  void setTransmissionColor(const PhColor &color);
  float transmissionDepth() const;
  void setTransmissionDepth(float metres);
  // How far red, green and blue go apart as they are bent: so much of what the
  // Abbe number says, which is the lower the more they do. Diamond has 55,
  // flint glass 30, window glass 60. Not where nothing is bent.
  float transmissionDispersionScale() const;
  void setTransmissionDispersionScale(float v);
  float transmissionDispersionAbbeNumber() const;
  void setTransmissionDispersionAbbeNumber(float v);
  // How far light goes inside before it comes out again, in metres. The
  // further, the more what is behind is moved. 0 is a pane, which moves
  // nothing.
  float geometryThickness() const;
  void setGeometryThickness(float metres);
  // Whether the mesh is all there is of it, a sheet with the air behind: a
  // leaf, paper, cloth, a window, a bubble. What goes into it (subsurface) then
  // comes out on either side, right where it went in, and the radius counts for
  // nothing; what goes through (transmission) is not bent, has its colour
  // whatever the depth is, and is mirrored by the far side as well. Both sides
  // of the mesh are drawn only where it is double-sided.
  bool geometryThinWalled() const;
  void setGeometryThinWalled(bool on);

  // Subsurface (OpenPBR subsurface_*): how much of what is not metal light goes
  // into, to come out again beside, which softens shadows and creases: skin,
  // wax, marble, milk. Not of one that is transparent, and without the fuzz's
  // colour map; one that is thin may be transparent and has the map.
  float subsurfaceWeight() const;
  void setSubsurfaceWeight(float v);
  // How much of the light comes out again. On one that is thin the base
  // colour's map colours this too.
  PhColor subsurfaceColor() const;
  void setSubsurfaceColor(const PhColor &color);
  // How far it goes inside before it is turned, in metres, and how much of
  // that each colour does.
  float subsurfaceRadius() const;
  void setSubsurfaceRadius(float metres);
  PhColor subsurfaceRadiusScale() const;
  void setSubsurfaceRadiusScale(const PhColor &scale);
  // Which side it comes out on, where it can on both: from -1, that it went in
  // on, to 1, the far one. As much on each at 0. What goes on beside is not
  // changed by it.
  float subsurfaceScatterAnisotropy() const;
  void setSubsurfaceScatterAnisotropy(float v);
  // How much of what comes through something thick is seen: ears, wax, grapes
  // before a light. How thick it is a light's shadow map says, or without one,
  // and for light from all round, geometryThickness.
  float subsurfaceTranslucency() const;
  void setSubsurfaceTranslucency(float v);

  // Emission (OpenPBR emission_*). Luminance is relative here, on the same
  // footing as a light's intensity, until the renderer carries absolute units.
  PhColor emissionColor() const;
  void setEmissionColor(const PhColor &color);
  float emissionLuminance() const;
  void setEmissionLuminance(float v);

  // Ambient occlusion. Not an OpenPBR parameter -- a real-time stand-in for the
  // shadowing a full light transport would compute -- so it takes OpenPBR's
  // `geometry_*` naming for attributes that describe the surface's shape.
  float geometryOcclusion() const;
  void setGeometryOcclusion(float v);

  // How the maps lie on the surface, PhUvPlacement's three. Not a shading
  // parameter: it changes where the maps are sampled, not what the surface is.
  PhVector2f uvScale() const;
  void setUvScale(const PhVector2f &scale);
  PhVector2f uvOffset() const;
  void setUvOffset(const PhVector2f &offset);
  float uvRotation() const;
  void setUvRotation(float degrees);
  // Of the mesh's two sets of texture coordinates. A map that lies by one the
  // mesh does not have is not there.
  int uvSet() const;
  void setUvSet(int set);
  // The maps that lie another way: each by what is said here alone, whatever
  // the three above are.
  std::vector<PhMapPlacement> mapPlacements() const;
  void setMapPlacements(std::vector<PhMapPlacement> placements);
  // How this one lies.
  PhUvPlacement placementOf(PhPbrMap map) const;

  // Texture maps (all optional), each named for the parameter it drives. Held
  // as resource references (refType) so they serialize by id and edit as object
  // references in the property panel.
  void setBaseColorMap(PhRef<PhTextureResource> tex);
  void setNormalMap(PhRef<PhTextureResource> tex);
  // glTF's packing: green is roughness, blue is metalness.
  void setMetalnessRoughnessMap(PhRef<PhTextureResource> tex);
  void setGeometryOcclusionMap(PhRef<PhTextureResource> tex);
  void setEmissionColorMap(PhRef<PhTextureResource> tex);
  // Which way the tangent goes in red and green, from -1 to 1 along the
  // texture's right and up, before the rotation; blue multiplies the
  // anisotropy. glTF's packing.
  void setSpecularRoughnessAnisotropyMap(PhRef<PhTextureResource> tex);
  // Multiplies the fuzz: its brightest channel how much of it there is, the
  // others by that its colour.
  void setFuzzColorMap(PhRef<PhTextureResource> tex);
  // Its alpha multiplies the roughness, as glTF has it: one picture is often
  // both.
  void setFuzzRoughnessMap(PhRef<PhTextureResource> tex);
  // Red multiplies the coat's weight, green its roughness, as glTF has them:
  // one picture may be both.
  void setCoatWeightMap(PhRef<PhTextureResource> tex);
  void setCoatRoughnessMap(PhRef<PhTextureResource> tex);
  // The coat's own (OpenPBR geometry_coat_normal).
  void setCoatNormalMap(PhRef<PhTextureResource> tex);

  PhRef<PhTextureResource> baseColorMap() const;
  PhRef<PhTextureResource> normalMap() const;
  PhRef<PhTextureResource> metalnessRoughnessMap() const;
  PhRef<PhTextureResource> geometryOcclusionMap() const;
  PhRef<PhTextureResource> emissionColorMap() const;
  PhRef<PhTextureResource> specularRoughnessAnisotropyMap() const;
  PhRef<PhTextureResource> fuzzColorMap() const;
  PhRef<PhTextureResource> fuzzRoughnessMap() const;
  PhRef<PhTextureResource> coatWeightMap() const;
  PhRef<PhTextureResource> coatRoughnessMap() const;
  PhRef<PhTextureResource> coatNormalMap() const;

  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  bool hasLiveTexture() const override;
  void updateTextures() override;
  bool isTransparent() const override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  float lightThrough() const override;
  bool scattersLight() const override;

protected:
  std::optional<ShadowCutout> alphaSource() const override;
  bool readsSecondTexCoords() const override;
  void beginDraw() override;
  const char *fragmentShaderName() const override;
  bool endsBlended() const override { return true; }
  // 11 material maps, the environment's 2, the two atlases and the view's
  // occlusion: as many as a stage may have. Of one that is seen through, what
  // is behind it is where the fuzz's two maps are; of one that scatters light,
  // the light it gets is where the first is. A plain one has the first 5 maps
  // alone.
  uint32_t fragmentSamplerCount() const override;
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  uint32_t environmentSamplerSlot() const override;
  // The simple view drops the microfacet model and the environment; what
  // survives is the base colour, the maps that describe it, and the lights.
  const char *simpleFragmentShaderName() const override {
    return "surface_lit";
  }
  void bindSimpleParameters(PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx) override;
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;
};
