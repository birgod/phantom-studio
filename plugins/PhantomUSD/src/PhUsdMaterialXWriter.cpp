#include "PhUsdMaterialXWriter.hpp"

#include "core/PhColor.hpp"
#include "core/PhUvPlacement.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "PhUsdNames.hpp"

#include <initializer_list>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usdShade/shader.h>

using namespace pxr;

namespace {

using FileOf =
    std::function<std::string(const std::shared_ptr<PhTextureResource> &)>;

// What an input is given: a constant, or what another node puts out.
struct Given {
  SdfValueTypeName type;
  VtValue value;
  UsdShadeOutput from;

  explicit operator bool() const { return bool(type); }
};

Given number(float value) {
  return {SdfValueTypeNames->Float, VtValue(value), {}};
}
Given yes() { return {SdfValueTypeNames->Bool, VtValue(true), {}}; }
Given pair(float x, float y) {
  return {SdfValueTypeNames->Float2, VtValue(GfVec2f(x, y)), {}};
}
Given text(const char *value) {
  return {SdfValueTypeNames->String, VtValue(std::string(value)), {}};
}
Given color(const PhColor &c) {
  return {SdfValueTypeNames->Color3f, VtValue(GfVec3f(c.r, c.g, c.b)), {}};
}

bool isWhite(const PhColor &c) {
  return c.r == 1.0f && c.g == 1.0f && c.b == 1.0f;
}

bool hasOwnCoatNormal(const PhPbrMaterial3dResource &from) {
  const auto coat = from.coatNormalMap().shared();
  return coat != from.normalMap().shared() ||
         (coat && from.placementOf(PhPbrMap::CoatNormal) !=
                      from.placementOf(PhPbrMap::Normal));
}

class Network {
public:
  Network(const UsdShadeMaterial &to, const FileOf &fileOf)
      : _stage(to.GetPrim().GetStage()), _path(to.GetPath()), _fileOf(fileOf) {}

  using Inputs = std::initializer_list<std::pair<const char *, Given>>;
  Given node(const char *name, const char *id, const Inputs &inputs,
             const SdfValueTypeName &type) {
    UsdShadeShader shader = shaderAt(name, id);
    for (const auto &[input, given] : inputs)
      set(shader, input, given);
    return outOf(shader, "out", type);
  }
  UsdShadeShader shaderAt(const char *name, const char *id) {
    auto shader =
        UsdShadeShader::Define(_stage, phUsdFreePath(_stage, _path, name));
    shader.CreateIdAttr().Set(TfToken(id));
    return shader;
  }
  static void set(UsdShadeShader &shader, const char *name,
                  const Given &given) {
    const UsdShadeInput input = shader.CreateInput(TfToken(name), given.type);
    if (given.from)
      input.ConnectToSource(given.from);
    else
      input.Set(given.value);
  }

  // Nothing without a file. "color3", "color4", "vector3" or "vector4": a
  // colour is encoded as pictures have them.
  Given picture(const std::shared_ptr<PhTextureResource> &texture,
                const PhUvPlacement &lies, const std::string &kind) {
    const std::string file = _fileOf(texture);
    if (file.empty())
      return {};
    for (const auto &[made, place, as, given] : _pictures)
      if (made == texture && place == lies && as == kind)
        return given;
    const bool isColor = kind.starts_with("color");
    const bool isFour = kind.ends_with("4");
    const auto wrap = [](PhTextureWrap mode) {
      return text(mode == PhTextureWrap::ClampToEdge      ? "clamp"
                  : mode == PhTextureWrap::MirroredRepeat ? "mirror"
                                                          : "periodic");
    };
    const Given at = placeAt(lies);
    UsdShadeShader image =
        shaderAt("OpenPbr_Picture", ("ND_image_" + kind).c_str());
    set(image, "file",
        {SdfValueTypeNames->Asset, VtValue(SdfAssetPath(file)), {}});
    if (isColor)
      image.GetInput(TfToken("file"))
          .GetAttr()
          .SetColorSpace(TfToken("srgb_texture"));
    set(image, "uaddressmode", wrap(texture->wrapU()));
    set(image, "vaddressmode", wrap(texture->wrapV()));
    set(image, "texcoord", at);
    const auto &types = SdfValueTypeNames;
    const Given given =
        outOf(image, "out",
              isColor ? (isFour ? types->Color4f : types->Color3f)
                      : (isFour ? types->Float4 : types->Float3));
    _pictures.emplace_back(texture, lies, kind, given);
    return given;
  }

  // One channel of what puts out several.
  Given channel(const Given &of, int at) {
    const auto [found, fresh] =
        _separated.emplace(of.from.GetPrim().GetPath(), UsdShadeShader());
    const bool isColor = of.type == SdfValueTypeNames->Color3f ||
                         of.type == SdfValueTypeNames->Color4f;
    const bool isFour = of.type == SdfValueTypeNames->Color4f ||
                        of.type == SdfValueTypeNames->Float4;
    if (fresh) {
      found->second = shaderAt(
          "OpenPbr_Channels",
          isColor ? (isFour ? "ND_separate4_color4" : "ND_separate3_color3")
                  : (isFour ? "ND_separate4_vector4" : "ND_separate3_vector3"));
      set(found->second, "in", of);
    }
    const std::string name =
        std::string("out") + (isColor ? "rgba" : "xyzw")[at];
    return outOf(found->second, name.c_str(), SdfValueTypeNames->Float);
  }

  Given times(const Given &a, float by) {
    return by == 1.0f ? a
                      : node("OpenPbr_Times", "ND_multiply_float",
                             {{"in1", a}, {"in2", number(by)}},
                             SdfValueTypeNames->Float);
  }
  Given times(const Given &a, const PhColor &by) {
    return isWhite(by) ? a
                       : node("OpenPbr_Tinted", "ND_multiply_color3",
                              {{"in1", a}, {"in2", color(by)}},
                              SdfValueTypeNames->Color3f);
  }
  Given most(const Given &a, const Given &b) {
    return node("OpenPbr_Most", "ND_max_float", {{"in1", a}, {"in2", b}},
                SdfValueTypeNames->Float);
  }

  // That channel of the picture times the number, or without one the number.
  Given numberOf(const std::shared_ptr<PhTextureResource> &texture,
                 const PhUvPlacement &lies, int at, float by) {
    const Given drawn = picture(texture, lies, at == 3 ? "vector4" : "vector3");
    return drawn ? times(channel(drawn, at), by) : number(by);
  }
  Given colorOf(const std::shared_ptr<PhTextureResource> &texture,
                const PhUvPlacement &lies, const PhColor &by) {
    const Given drawn = picture(texture, lies, "color3");
    return drawn ? times(drawn, by) : color(by);
  }
  // Nothing without a picture.
  Given normalOf(const std::shared_ptr<PhTextureResource> &texture,
                 const PhUvPlacement &lies) {
    const Given drawn = picture(texture, lies, "vector3");
    return drawn ? node("OpenPbr_Normal", "ND_normalmap_float", {{"in", drawn}},
                        SdfValueTypeNames->Float3)
                 : Given{};
  }

private:
  static Given outOf(UsdShadeShader &shader, const char *name,
                     const SdfValueTypeName &type) {
    return {type, {}, shader.CreateOutput(TfToken(name), type)};
  }

  // Scaled, turned and moved, as a UsdTransform2d does it.
  Given placeAt(const PhUvPlacement &lies) {
    for (const auto &[made, given] : _places)
      if (made == lies)
        return given;
    const auto &kFloat2 = SdfValueTypeNames->Float2;
    Given at =
        node("OpenPbr_Coordinates", "ND_geompropvalue_vector2",
             {{"geomprop", text(lies.uvSet == 1 ? "st1" : "st")}}, kFloat2);
    if (lies.scale.x() != 1.0f || lies.scale.y() != 1.0f)
      at = node("OpenPbr_Scaled", "ND_multiply_vector2",
                {{"in1", at}, {"in2", pair(lies.scale.x(), lies.scale.y())}},
                kFloat2);
    // MaterialX turns clockwise.
    if (lies.rotation != 0.0f)
      at = node("OpenPbr_Turned", "ND_rotate2d_vector2",
                {{"in", at}, {"amount", number(-lies.rotation)}}, kFloat2);
    // The engine counts from the top, a stage from the bottom.
    const PhVector2f bottom = lies.at(PhVector2f(0.0f, 1.0f));
    if (bottom.x() != 0.0f || bottom.y() != 1.0f)
      at = node("OpenPbr_Moved", "ND_add_vector2",
                {{"in1", at}, {"in2", pair(bottom.x(), 1.0f - bottom.y())}},
                kFloat2);
    _places.emplace_back(lies, at);
    return at;
  }

  UsdStageRefPtr _stage;
  SdfPath _path;
  const FileOf &_fileOf;
  std::vector<std::pair<PhUvPlacement, Given>> _places;
  std::vector<std::tuple<std::shared_ptr<PhTextureResource>, PhUvPlacement,
                         std::string, Given>>
      _pictures;
  std::map<SdfPath, UsdShadeShader> _separated;
};

} // namespace

bool phUsdNeedsMaterialX(const PhPbrMaterial3dResource &from) {
  return from.baseDiffuseRoughness() != 0.0f || from.specularWeight() != 1.0f ||
         !isWhite(from.specularColor()) ||
         from.specularRoughnessAnisotropy() > 0.0f ||
         from.fuzzWeight() > 0.0f || from.thinFilmWeight() > 0.0f ||
         from.transmissionWeight() > 0.0f || from.subsurfaceWeight() > 0.0f ||
         from.geometryThinWalled() ||
         (from.coatWeight() > 0.0f &&
          (from.coatIor() != 1.5f || from.coatDarkening() != 0.0f ||
           from.coatRoughnessAnisotropy() > 0.0f ||
           !isWhite(from.coatColor()) || hasOwnCoatNormal(from)));
}

void phUsdWriteMaterialX(const UsdShadeMaterial &to,
                         const PhPbrMaterial3dResource &from, bool colored,
                         const FileOf &fileOf) {
  const auto &kFloat = SdfValueTypeNames->Float;
  const auto &kFloat3 = SdfValueTypeNames->Float3;
  const auto &kColor = SdfValueTypeNames->Color3f;
  const auto &kToken = SdfValueTypeNames->Token;
  // Which MaterialX the names of the nodes are of; it may not be known here.
  UsdPrim prim = to.GetPrim();
  prim.AddAppliedSchema(TfToken("MaterialXConfigAPI"));
  prim.CreateAttribute(TfToken("config:mtlx:version"),
                       SdfValueTypeNames->String, false)
      .Set(std::string("1.39"));

  Network network(to, fileOf);
  UsdShadeShader surface =
      network.shaderAt("OpenPbr", "ND_open_pbr_surface_surfaceshader");
  to.CreateSurfaceOutput(TfToken("mtlx"))
      .ConnectToSource(surface.CreateOutput(TfToken("out"), kToken));
  const auto set = [&](const char *name, const Given &given) {
    Network::set(surface, name, given);
  };
  const auto lies = [&](PhPbrMap map) { return from.placementOf(map); };

  const PhColor base = from.baseColor();
  const float cutoff = from.alphaCutoff();
  const bool blends = from.transparent() || cutoff > 0.0f;
  Given opacity = number(base.a);
  if (const Given drawn = network.picture(from.baseColorMap().shared(),
                                          lies(PhPbrMap::BaseColor),
                                          blends ? "color4" : "color3")) {
    set("base_color",
        network.times(blends ? network.node("OpenPbr_Color",
                                            "ND_convert_color4_color3",
                                            {{"in", drawn}}, kColor)
                             : drawn,
                      base));
    if (blends)
      opacity = network.times(network.channel(drawn, 3), base.a);
  } else {
    set("base_color",
        colored ? network.node("OpenPbr_Color", "ND_geompropvalue_color3",
                               {{"geomprop", text("displayColor")},
                                {"default", color(base)}},
                               kColor)
                : color(base));
  }
  if (cutoff > 0.0f)
    opacity = network.node("OpenPbr_CutOut", "ND_ifgreatereq_float",
                           {{"value1", opacity},
                            {"value2", number(cutoff)},
                            {"in1", number(1.0f)},
                            {"in2", number(0.0f)}},
                           kFloat);
  if (blends)
    set("geometry_opacity", opacity);

  const auto surfaceMap = from.metalnessRoughnessMap().shared();
  const PhUvPlacement surfaceLies = lies(PhPbrMap::MetalnessRoughness);
  set("base_metalness",
      network.numberOf(surfaceMap, surfaceLies, 2, from.baseMetalness()));
  set("specular_roughness",
      network.numberOf(surfaceMap, surfaceLies, 1, from.specularRoughness()));
  set("base_diffuse_roughness", number(from.baseDiffuseRoughness()));
  set("specular_weight", number(from.specularWeight()));
  set("specular_color", color(from.specularColor()));
  set("specular_ior", number(from.specularIor()));
  if (const Given normal =
          network.normalOf(from.normalMap().shared(), lies(PhPbrMap::Normal)))
    set("geometry_normal", normal);

  // The tangent, or the mesh's own, turned; for the names of the nodes `name`.
  const auto turned = [&](Given tangent, float turn, const std::string &name) {
    if (turn == 0.0f)
      return tangent;
    if (!tangent)
      tangent = network.node((name + "Tangent").c_str(), "ND_tangent_vector3",
                             {{"space", text("world")}}, kFloat3);
    const Given up = network.node((name + "Up").c_str(), "ND_normal_vector3",
                                  {{"space", text("world")}}, kFloat3);
    // Clockwise, as above.
    return network.node(
        (name + "Turned").c_str(), "ND_rotate3d_vector3",
        {{"in", tangent}, {"amount", number(-turn)}, {"axis", up}}, kFloat3);
  };
  if (from.specularRoughnessAnisotropy() > 0.0f) {
    const auto map = from.specularRoughnessAnisotropyMap().shared();
    const PhUvPlacement place = lies(PhPbrMap::SpecularRoughnessAnisotropy);
    set("specular_roughness_anisotropy",
        network.numberOf(map, place, 2, from.specularRoughnessAnisotropy()));
    // Its red and green are a normal that lies flat: the tangent.
    const Given drawn = network.picture(map, place, "vector3");
    Given tangent;
    if (drawn) {
      const Given flat = network.node("OpenPbr_Way", "ND_combine3_vector3",
                                      {{"in1", network.channel(drawn, 0)},
                                       {"in2", network.channel(drawn, 1)},
                                       {"in3", number(0.5f)}},
                                      kFloat3);
      tangent = network.node("OpenPbr_Tangent", "ND_normalmap_float",
                             {{"in", flat}}, kFloat3);
    }
    tangent = turned(tangent, from.geometryTangentRotation(), "OpenPbr_");
    if (tangent)
      set("geometry_tangent", tangent);
  }

  if (from.coatWeight() > 0.0f) {
    set("coat_weight",
        network.numberOf(from.coatWeightMap().shared(),
                         lies(PhPbrMap::CoatWeight), 0, from.coatWeight()));
    set("coat_roughness", network.numberOf(from.coatRoughnessMap().shared(),
                                           lies(PhPbrMap::CoatRoughness), 1,
                                           from.coatRoughness()));
    set("coat_ior", number(from.coatIor()));
    set("coat_color", color(from.coatColor()));
    // Written at 0 as well: left out it would be 1.
    set("coat_darkening", number(from.coatDarkening()));
    if (from.coatRoughnessAnisotropy() > 0.0f) {
      set("coat_roughness_anisotropy", number(from.coatRoughnessAnisotropy()));
      if (const Given tangent =
              turned({}, from.geometryCoatTangentRotation(), "OpenPbr_Coat"))
        set("geometry_coat_tangent", tangent);
    }
    // Without one of its own it is as smooth as the mesh, there as here.
    if (const Given normal = network.normalOf(from.coatNormalMap().shared(),
                                              lies(PhPbrMap::CoatNormal)))
      set("geometry_coat_normal", normal);
  }

  if (from.thinFilmWeight() > 0.0f) {
    set("thin_film_weight", number(from.thinFilmWeight()));
    set("thin_film_thickness", number(from.thinFilmThickness()));
    set("thin_film_ior", number(from.thinFilmIor()));
  }

  if (from.fuzzWeight() > 0.0f) {
    const Given tint =
        network.colorOf(from.fuzzColorMap().shared(), lies(PhPbrMap::FuzzColor),
                        from.fuzzColor());
    if (tint.from) {
      // Its brightest channel is how much there is, which leaves the others by
      // that for its colour; black is none, not black fibres.
      const Given brightest =
          network.most(network.most(network.most(network.channel(tint, 0),
                                                 network.channel(tint, 1)),
                                    network.channel(tint, 2)),
                       number(0.0001f));
      set("fuzz_weight", network.times(brightest, from.fuzzWeight()));
      set("fuzz_color",
          network.node("OpenPbr_Fuzz", "ND_divide_color3FA",
                       {{"in1", tint}, {"in2", brightest}}, kColor));
    } else {
      set("fuzz_weight", number(from.fuzzWeight()));
      set("fuzz_color", tint);
    }
    set("fuzz_roughness", network.numberOf(from.fuzzRoughnessMap().shared(),
                                           lies(PhPbrMap::FuzzRoughness), 3,
                                           from.fuzzRoughness()));
  }

  if (from.geometryThinWalled())
    set("geometry_thin_walled", yes());
  if (from.transmissionWeight() > 0.0f) {
    set("transmission_weight", number(from.transmissionWeight()));
    set("transmission_color", color(from.transmissionColor()));
    set("transmission_depth", number(from.transmissionDepth()));
    if (from.transmissionDispersionScale() > 0.0f) {
      set("transmission_dispersion_scale",
          number(from.transmissionDispersionScale()));
      set("transmission_dispersion_abbe_number",
          number(from.transmissionDispersionAbbeNumber()));
    }
  }
  if (from.subsurfaceWeight() > 0.0f) {
    set("subsurface_weight", number(from.subsurfaceWeight()));
    // The base colour's map colours what is thin from within, too.
    set("subsurface_color",
        from.geometryThinWalled()
            ? network.colorOf(from.baseColorMap().shared(),
                              lies(PhPbrMap::BaseColor), from.subsurfaceColor())
            : color(from.subsurfaceColor()));
    set("subsurface_radius", number(from.subsurfaceRadius()));
    set("subsurface_radius_scale", color(from.subsurfaceRadiusScale()));
    set("subsurface_scatter_anisotropy",
        number(from.subsurfaceScatterAnisotropy()));
  }

  if (from.emissionLuminance() > 0.0f) {
    set("emission_color",
        network.colorOf(from.emissionColorMap().shared(),
                        lies(PhPbrMap::EmissionColor), from.emissionColor()));
    set("emission_luminance", number(from.emissionLuminance()));
  }
}
