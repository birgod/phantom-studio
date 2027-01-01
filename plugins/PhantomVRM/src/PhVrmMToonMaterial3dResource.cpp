#include "PhVrmMToonMaterial3dResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhByteArray.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace {

using Parameters = PhVrmMToonMaterial3dResource::Parameters;

// Must match MaterialBlock in mtoon.frag.hlsl (std140).
struct MToonBlock {
  float baseColor[4];
  float shadeColor[4];
  float shading[4];
  float emissive[4];
  float matcapColor[4];
  float rimColor[4];
  float rim[4];
  float outlineColor[4];
  float uvTransform[4];
  float uvAnimation[4];
  float cameraPos[4];
  float alpha[4];
  int32_t maps[4];
};
static_assert(sizeof(MToonBlock) == 208, "MToonBlock must be 208 bytes");

// Must match OutlineBlock in mtoon_outline.vert.hlsl (std140).
struct OutlineBlock {
  float viewProjection[16];
  float outline[4];
  float uvTransform[4];
};
static_assert(sizeof(OutlineBlock) == 96, "OutlineBlock must be 96 bytes");

void put(float (&out)[4], const PhColor &c, float a) {
  out[0] = c.r;
  out[1] = c.g;
  out[2] = c.b;
  out[3] = a;
}

// The maps in mtoon.frag's register order.
std::array<const PhRef<PhTextureResource> *, 8> mapsOf(const Parameters &p) {
  return {&p.baseColorMap,   &p.shadeMultiplyMap,  &p.shadingShiftMap,
          &p.normalMap,      &p.emissionColorMap,  &p.matcapMap,
          &p.rimMultiplyMap, &p.uvAnimationMaskMap};
}

// Seconds the UV animation has run: one clock for every material, so those
// that scroll together stay together.
float animationTime() {
  static const auto start = std::chrono::steady_clock::now();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  // Kept small enough for a float to tell frames apart.
  return static_cast<float>(std::fmod(seconds, 3600.0));
}

} // namespace

PhVrmMToonMaterial3dResource::PhVrmMToonMaterial3dResource()
    : _drawn(std::make_shared<const Parameters>()) {}

std::shared_ptr<PhVrmMToonMaterial3dResource>
PhVrmMToonMaterial3dResource::fromVrm(
    const PhVrmMToon &m,
    const std::function<std::shared_ptr<PhTextureResource>(int)> &textureOf,
    std::shared_ptr<PhVrmMToonMaterial3dResource> material) {
  if (!material)
    material = std::make_shared<PhVrmMToonMaterial3dResource>();
  const auto map = [&](int index) {
    return PhRef<PhTextureResource>(index >= 0 ? textureOf(index) : nullptr);
  };
  material->setDoubleSided(m.doubleSided);
  material->setTransparent(m.alpha == PhVrmMToon::Alpha::Blend);
  material->setAlphaCutoff(m.alpha == PhVrmMToon::Alpha::Mask ? m.alphaCutoff
                                                              : 0.0f);
  material->setRenderOrder(m.renderQueueOffset);
  material->setTransparentWithZWrite(m.transparentWithZWrite);
  material->edit(
      [&](Parameters &p) {
        p.baseColor = m.baseColor;
        p.baseColorMap = map(m.baseColorTexture);
        p.shadeColor = m.shadeColor;
        p.shadeMultiplyMap = map(m.shadeMultiplyTexture);
        p.shadingShift = m.shadingShift;
        p.shadingShiftMap = map(m.shadingShiftTexture);
        p.shadingShiftMapScale = m.shadingShiftTextureScale;
        p.shadingToony = m.shadingToony;
        p.giEqualization = m.giEqualization;
        p.normalMap = map(m.normalTexture);
        p.normalScale = m.normalScale;
        p.emissionColor = m.emissive;
        p.emissionColorMap = map(m.emissiveTexture);
        p.matcapColor = m.matcapColor;
        p.matcapMap = map(m.matcapTexture);
        p.rimColor = m.rimColor;
        p.rimMultiplyMap = map(m.rimMultiplyTexture);
        p.rimLightingMix = m.rimLightingMix;
        p.rimFresnelPower = m.rimFresnelPower;
        p.rimLift = m.rimLift;
        p.outlineWidthMode =
            m.outlineWidthMode == PhVrmMToon::OutlineWidth::World
                ? PhVrmOutlineWidthMode::WorldCoordinates
            : m.outlineWidthMode == PhVrmMToon::OutlineWidth::Screen
                ? PhVrmOutlineWidthMode::ScreenCoordinates
                : PhVrmOutlineWidthMode::None;
        p.outlineWidth = m.outlineWidth;
        p.outlineWidthMap = map(m.outlineWidthMultiplyTexture);
        p.outlineColor = m.outlineColor;
        p.outlineLightingMix = m.outlineLightingMix;
        p.uvAnimationMaskMap = map(m.uvAnimationMaskTexture);
        p.uvAnimationScrollX = m.uvAnimationScrollX;
        p.uvAnimationScrollY = m.uvAnimationScrollY;
        p.uvAnimationRotation = m.uvAnimationRotation;
        p.uvOffset = m.uvOffset;
        p.uvScale = m.uvScale;
      },
      nullptr);
  return material;
}

std::shared_ptr<PhVrmMToonMaterial3dResource>
PhVrmMToonMaterial3dResource::copy() const {
  auto out = std::make_shared<PhVrmMToonMaterial3dResource>();
  out->setName(name());
  out->takeSurface(*this);
  out->setRenderOrder(renderOrder());
  out->setTransparentWithZWrite(_transparentWithZWrite);
  out->edit([&](Parameters &p) { p = _parameters; }, nullptr);
  return out;
}

std::optional<PhMaterial3dResource::ShadowCutout>
PhVrmMToonMaterial3dResource::alphaSource() const {
  const auto p = _drawn.get();
  ShadowCutout out;
  out.texture = p->baseColorMap.shared();
  out.alpha = p->baseColor.a;
  out.placement = {p->uvScale, p->uvOffset};
  return out;
}

void PhVrmMToonMaterial3dResource::setTransparentWithZWrite(bool write) {
  if (_transparentWithZWrite == write)
    return;
  _transparentWithZWrite = write;
  notifyPropertyChanged("transparentWithZWrite");
}

void PhVrmMToonMaterial3dResource::edit(
    const std::function<void(Parameters &)> &change, const char *property) {
  change(_parameters);
  _drawn.set(std::make_shared<const Parameters>(_parameters));
  if (property)
    notifyPropertyChanged(property);
}

bool PhVrmMToonMaterial3dResource::hasOutline() const {
  return _parameters.outlineWidthMode != PhVrmOutlineWidthMode::None &&
         _parameters.outlineWidth > 0.0f;
}

void PhVrmMToonMaterial3dResource::bindFor(
    PhSurfaceMaterial3dResource &binder, PhGpuCommandBuffer &cb,
    const PhMaterialRenderContext &ctx) const {
  const auto p = _drawn.get();
  MToonBlock block{};
  int32_t present = 0;
  const auto maps = mapsOf(*p);
  for (uint32_t slot = 0; slot < maps.size(); ++slot) {
    binder.bindTexture(cb, slot, maps[slot]->shared());
    if (*maps[slot])
      present |= 1 << slot;
  }
  put(block.baseColor, p->baseColor, p->baseColor.a);
  put(block.shadeColor, p->shadeColor, p->shadingToony);
  block.shading[0] = p->shadingShift;
  block.shading[1] = p->shadingShiftMapScale;
  block.shading[2] = p->giEqualization;
  block.shading[3] = p->normalScale;
  put(block.emissive, p->emissionColor, 1.0f);
  put(block.matcapColor, p->matcapColor, 1.0f);
  put(block.rimColor, p->rimColor, p->rimLightingMix);
  block.rim[0] = p->rimFresnelPower;
  block.rim[1] = p->rimLift;
  put(block.outlineColor, p->outlineColor, p->outlineLightingMix);
  block.uvTransform[0] = p->uvScale.x();
  block.uvTransform[1] = p->uvScale.y();
  block.uvTransform[2] = p->uvOffset.x();
  block.uvTransform[3] = p->uvOffset.y();
  block.uvAnimation[0] = p->uvAnimationScrollX;
  block.uvAnimation[1] = p->uvAnimationScrollY;
  block.uvAnimation[2] = p->uvAnimationRotation;
  block.uvAnimation[3] = animationTime();
  block.cameraPos[0] = ctx.cameraPosition.x();
  block.cameraPos[1] = ctx.cameraPosition.y();
  block.cameraPos[2] = ctx.cameraPosition.z();
  block.alpha[0] = alphaCutoff();
  block.alpha[1] = isTransparent() ? 1.0f : 0.0f;
  block.maps[0] = present;
  block.maps[1] = static_cast<int32_t>(ctx.facing());
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
}

void PhVrmMToonMaterial3dResource::bindOutlineVertexFor(
    PhSurfaceMaterial3dResource &binder, PhGpuCommandBuffer &cb,
    const PhMaterialRenderContext &ctx) const {
  const auto p = _drawn.get();
  binder.bindVertexTexture(cb, 0, p->outlineWidthMap.shared());
  OutlineBlock block{};
  std::memcpy(block.viewProjection, ctx.viewProjection.data(),
              sizeof(block.viewProjection));
  block.outline[0] =
      p->outlineWidthMode == PhVrmOutlineWidthMode::ScreenCoordinates ? 2.0f
                                                                      : 1.0f;
  block.outline[1] = p->outlineWidth;
  block.outline[2] = p->outlineWidthMap ? 1.0f : 0.0f;
  block.uvTransform[0] = p->uvScale.x();
  block.uvTransform[1] = p->uvScale.y();
  block.uvTransform[2] = p->uvOffset.x();
  block.uvTransform[3] = p->uvOffset.y();
  cb.pushVertexUniformData(
      1, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
}

PhVrmMToonOutlineMaterial3dResource::PhVrmMToonOutlineMaterial3dResource() {
  // Inside out: the faces away from the camera are the outline.
  setDoubleSided(false);
}

PhRef<PhVrmMToonMaterial3dResource>
PhVrmMToonOutlineMaterial3dResource::surface() const {
  return _surface;
}

void PhVrmMToonOutlineMaterial3dResource::setSurface(
    PhRef<PhVrmMToonMaterial3dResource> surface) {
  _surface = std::move(surface);
  notifyPropertyChanged("surface");
}

bool PhVrmMToonOutlineMaterial3dResource::isTransparent() const {
  const auto *surface = _surface.get();
  return surface && surface->isTransparent();
}

int PhVrmMToonOutlineMaterial3dResource::renderOrder() const {
  const auto *surface = _surface.get();
  return surface ? surface->renderOrder()
                 : PhSurfaceMaterial3dResource::renderOrder();
}

bool PhVrmMToonOutlineMaterial3dResource::bind(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto *surface = _surface.get();
  // No outline: the draw is skipped. Nor where only the shape counts.
  if (!surface || !surface->hasOutline() ||
      ctx.shadingMode == PhShadingMode::Wireframe ||
      ctx.shadingMode == PhShadingMode::Solid ||
      ctx.topology != PhMesh3d::Topology::Triangles)
    return false;
  return PhSurfaceMaterial3dResource::bind(cb, ctx);
}

void PhVrmMToonOutlineMaterial3dResource::bindVertexParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  if (const auto *surface = _surface.get())
    surface->bindOutlineVertexFor(*this, cb, ctx);
}

void PhVrmMToonOutlineMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  if (const auto *surface = _surface.get())
    surface->bindFor(*this, cb, ctx);
}

namespace {

using Material = PhVrmMToonMaterial3dResource;

template <auto Member> auto get() {
  return [](const Material &m) { return m.parameters().*Member; };
}

template <auto Member, PhVrmPropertyName property> auto set() {
  using Value =
      std::remove_cvref_t<decltype(std::declval<Parameters>().*Member)>;
  return [](Material &m, const Value &value) {
    m.edit([&](Parameters &p) { p.*Member = value; }, property.value);
  };
}

} // namespace

PH_REGISTRATION {
  PhEnum<PhVrmOutlineWidthMode>("VrmOutlineWidthMode")
      .module("VRM")
      .value("None", PhVrmOutlineWidthMode::None)
      .value("WorldCoordinates", PhVrmOutlineWidthMode::WorldCoordinates)
      .value("ScreenCoordinates", PhVrmOutlineWidthMode::ScreenCoordinates);

  PhType<Material>("VrmMToonMaterial3dResource")
      .module("VRM")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .typeMeta(PhMeta::Description,
                "VRM's toon shading (MToon): lit towards the base colour, "
                "shaded towards the shade colour, with a rim, a matcap and an "
                "outline.")
      .property("transparentWithZWrite", &Material::transparentWithZWrite,
                &Material::setTransparentWithZWrite)
      .meta(PhMeta::Description,
            "Blended, yet writes depth, so its own far side stays hidden "
            "behind its near.")
      .property("baseColor", get<&Parameters::baseColor>(),
                set<&Parameters::baseColor, "baseColor">())
      .meta(PhMeta::Description, "The colour where light falls (linear).")
      .property("baseColorMap", &Material::map<&Parameters::baseColorMap>,
                &Material::setMap<&Parameters::baseColorMap, "baseColorMap">)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description, "Multiplies the base colour and opacity.")
      .property("shadeColor", get<&Parameters::shadeColor>(),
                set<&Parameters::shadeColor, "shadeColor">())
      .meta(PhMeta::Description, "The colour in shade (linear).")
      .property(
          "shadeMultiplyMap", &Material::map<&Parameters::shadeMultiplyMap>,
          &Material::setMap<&Parameters::shadeMultiplyMap, "shadeMultiplyMap">)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description, "Multiplies the shade colour.")
      .property("shadingShift", get<&Parameters::shadingShift>(),
                set<&Parameters::shadingShift, "shadingShift">())
      .meta(PhMeta::Description,
            "Moves where the shade begins: up lights more of the surface.")
      .property(
          "shadingShiftMap", &Material::map<&Parameters::shadingShiftMap>,
          &Material::setMap<&Parameters::shadingShiftMap, "shadingShiftMap">)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description, "Adds to the shift, by its red, scaled.")
      .property(
          "shadingShiftMapScale", get<&Parameters::shadingShiftMapScale>(),
          set<&Parameters::shadingShiftMapScale, "shadingShiftMapScale">())
      .meta(PhMeta::Description, "How far the shift map moves the shade.")
      .property("shadingToony", get<&Parameters::shadingToony>(),
                set<&Parameters::shadingToony, "shadingToony">())
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How sharply light turns to shade: 0 smoothly, 1 at once.")
      .property("giEqualization", get<&Parameters::giEqualization>(),
                set<&Parameters::giEqualization, "giEqualization">())
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How evenly the light from everywhere falls: 1 the same from every "
            "side.")
      .property("normalMap", &Material::map<&Parameters::normalMap>,
                &Material::setMap<&Parameters::normalMap, "normalMap">)
      .meta(PhMeta::PictureUse, "Normal")
      .meta(PhMeta::Description, "Bends the surface's normal.")
      .property("normalScale", get<&Parameters::normalScale>(),
                set<&Parameters::normalScale, "normalScale">())
      .meta(PhMeta::Description, "How far the normal map bends it.")
      .property("emissionColor", get<&Parameters::emissionColor>(),
                set<&Parameters::emissionColor, "emissionColor">())
      .meta(PhMeta::Description, "Light the surface gives off (linear).")
      .property(
          "emissionColorMap", &Material::map<&Parameters::emissionColorMap>,
          &Material::setMap<&Parameters::emissionColorMap, "emissionColorMap">)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description, "Multiplies the emission.")
      .property("matcapColor", get<&Parameters::matcapColor>(),
                set<&Parameters::matcapColor, "matcapColor">())
      .meta(PhMeta::Description, "Multiplies the matcap (linear).")
      .property("matcapMap", &Material::map<&Parameters::matcapMap>,
                &Material::setMap<&Parameters::matcapMap, "matcapMap">)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description,
            "Added by the normal as the camera sees it: a sheen.")
      .property("rimColor", get<&Parameters::rimColor>(),
                set<&Parameters::rimColor, "rimColor">())
      .meta(PhMeta::Description,
            "Added at the edge of the silhouette (linear).")
      .property(
          "rimMultiplyMap", &Material::map<&Parameters::rimMultiplyMap>,
          &Material::setMap<&Parameters::rimMultiplyMap, "rimMultiplyMap">)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description, "Multiplies the rim and the matcap.")
      .property("rimLightingMix", get<&Parameters::rimLightingMix>(),
                set<&Parameters::rimLightingMix, "rimLightingMix">())
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much the rim takes the light's colour: 0 none.")
      .property("rimFresnelPower", get<&Parameters::rimFresnelPower>(),
                set<&Parameters::rimFresnelPower, "rimFresnelPower">())
      .meta(PhMeta::Description, "How tight to the edge the rim is.")
      .property("rimLift", get<&Parameters::rimLift>(),
                set<&Parameters::rimLift, "rimLift">())
      .meta(PhMeta::Description, "Widens the rim inwards.")
      .property("outlineWidthMode", &Material::outlineWidthMode,
                &Material::setOutlineWidthMode)
      .meta(PhMeta::Description,
            "How the outline is measured: in metres, or of the screen's "
            "height; none draws no outline.")
      .property("outlineWidth", get<&Parameters::outlineWidth>(),
                set<&Parameters::outlineWidth, "outlineWidth">())
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How wide the outline is.")
      .property(
          "outlineWidthMap", &Material::map<&Parameters::outlineWidthMap>,
          &Material::setMap<&Parameters::outlineWidthMap, "outlineWidthMap">)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description,
            "Multiplies the width, by its green: black draws none.")
      .property("outlineColor", get<&Parameters::outlineColor>(),
                set<&Parameters::outlineColor, "outlineColor">())
      .meta(PhMeta::Description, "The outline's colour (linear).")
      .property("outlineLightingMix", get<&Parameters::outlineLightingMix>(),
                set<&Parameters::outlineLightingMix, "outlineLightingMix">())
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much the outline takes the surface's light: 0 none.")
      .property("uvAnimationMaskMap",
                &Material::map<&Parameters::uvAnimationMaskMap>,
                &Material::setMap<&Parameters::uvAnimationMaskMap,
                                  "uvAnimationMaskMap">)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description, "Where the UV animation moves, by its blue.")
      .property("uvAnimationScrollX", get<&Parameters::uvAnimationScrollX>(),
                set<&Parameters::uvAnimationScrollX, "uvAnimationScrollX">())
      .meta(PhMeta::Description, "UVs a second the textures scroll across.")
      .property("uvAnimationScrollY", get<&Parameters::uvAnimationScrollY>(),
                set<&Parameters::uvAnimationScrollY, "uvAnimationScrollY">())
      .meta(PhMeta::Description, "UVs a second the textures scroll down.")
      .property("uvAnimationRotation", get<&Parameters::uvAnimationRotation>(),
                set<&Parameters::uvAnimationRotation, "uvAnimationRotation">())
      .meta(PhMeta::Description, "Turns a second the textures spin.")
      .property("uvOffset", get<&Parameters::uvOffset>(),
                set<&Parameters::uvOffset, "uvOffset">())
      .meta(PhMeta::Description, "Where every texture is read from.")
      .property("uvScale", get<&Parameters::uvScale>(),
                set<&Parameters::uvScale, "uvScale">())
      .meta(PhMeta::Description, "How often every texture repeats.");

  PhType<PhVrmMToonOutlineMaterial3dResource>(
      "VrmMToonOutlineMaterial3dResource")
      .module("VRM")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .typeMeta(PhMeta::Description,
                "The outline of a VRM MToon material: its mesh pushed out and "
                "drawn inside out, as the surface's outline parameters say.")
      .property("surface", &PhVrmMToonOutlineMaterial3dResource::surface,
                &PhVrmMToonOutlineMaterial3dResource::setSurface)
      .meta(PhMeta::Description,
            "The MToon material whose outline this draws.");
}
