#include "PhShaderSurfaceNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderSurfaceNode::PhShaderSurfaceNode() {
  setName("Surface");
  addInput("baseColor", "float3");
  addInput("opacity", "float");
  addInput("metalness", "float");
  addInput("roughness", "float");
  addInput("normal", "float3");
  addInput("occlusion", "float");
  addInput("emission", "float3");
  addInput("emissionLuminance", "float");
  addInput("specularWeight", "float");
  addInput("specularIor", "float");
  addInput("specularColor", "float3");
  addInput("diffuseRoughness", "float");
  addInput("coatWeight", "float");
  addInput("coatRoughness", "float");
  addInput("coatIor", "float");
  addInput("coatDarkening", "float");
  addInput("coatNormal", "float3");
  addInput("coatColor", "float3");
  addInput("coatAnisotropy", "float");
  addInput("coatTangent", "float3");
  addInput("thinFilmWeight", "float");
  addInput("thinFilmThickness", "float");
  addInput("thinFilmIor", "float");
  addInput("anisotropy", "float");
  addInput("tangent", "float3");
  addInput("retroreflection", "float");
  addInput("fuzzWeight", "float");
  addInput("fuzzColor", "float3");
  addInput("fuzzRoughness", "float");
  addInput("transmissionWeight", "float");
  addInput("transmissionColor", "float3");
  addInput("transmissionDepth", "float");
  addInput("transmissionDispersionScale", "float");
  addInput("transmissionDispersionAbbeNumber", "float");
  addInput("thickness", "float");
  addInput("subsurfaceWeight", "float");
  addInput("subsurfaceColor", "float3");
  addInput("subsurfaceRadius", "float");
  addInput("subsurfaceRadiusScale", "float3");
  addInput("subsurfaceScatterAnisotropy", "float");
  addInput("subsurfaceTranslucency", "float");
  addInput("offset", "float3");
  addInput("lighting", "float3");
}

const char *PhShaderSurfaceNode::offsetInput(const PhShaderWriter &out) const {
  return out.wired("offset") || _offset.norm() > 0.0f ? "offset" : nullptr;
}

const char *PhShaderSurfaceNode::cutoutInput(const PhShaderWriter &out) const {
  return out.wired("opacity") || _opacity < 1.0f ? "opacity" : nullptr;
}

void PhShaderSurfaceNode::write(PhShaderWriter &out) const {
  // A cutout: what is not there is not drawn, depth included.
  out.line(std::format("float alpha = {};", out.input("opacity", 1)));
  out.line("phCovered = phCutOut(alpha, phParams.x);");
  out.line("if (phLaid() == PH_LAID_DEPTH) return 0.0;");
  const std::string emission =
      std::format("({}) * ({})", out.input("emission", 3),
                  out.input("emissionLuminance", 1));
  if (_shading == Shading::Unlit) {
    out.line(std::format("return phBlended(phFogged(({}) + {}, at.drawn), "
                         "(float3)0.0, at.drawn, alpha);",
                         out.input("baseColor", 3), emission));
    return;
  }
  const auto facing = [&](const char *input) {
    return std::format("phGraphSeenNormal(at, {})",
                       out.wired(input)
                           ? std::format("phGraphNormalize({}, at.normal)",
                                         out.input(input, 3))
                           : "at.normal");
  };
  const std::string normal = facing("normal");
  if (_shading == Shading::Custom) {
    const std::string color = out.local("color");
    out.line(
        std::format("const float3 {} = {};", color, out.input("baseColor", 3)));
    const std::string around = out.local("around");
    out.line(std::format("const float3 {} = {} * phLightAround({}) * "
                         "min(saturate({}), phAmbientOcclusion(at.drawn)) + "
                         "{};",
                         around, color, normal, out.input("occlusion", 1),
                         emission));
    // Matt, unless the graph says something else.
    const std::string lights = out.sumOfLights(
        "lighting", normal,
        std::format("{} * phLight.color * (phLight.shadow * "
                    "max(phGraphFacing(phLight, at, phShaded), 0.0))",
                    color));
    out.line(std::format("return phBlended(phFogged({} + {}, at.drawn), "
                         "(float3)0.0, at.drawn, alpha);",
                         around, lights));
    return;
  }
  out.line("PhPbrSurface surface;");
  const auto field = [&](const char *name, const std::string &value) {
    out.line(std::format("surface.{} = {};", name, value));
  };
  const auto number = [&](const char *name) {
    return std::format("saturate({})", out.input(name, 1));
  };
  // Light a surface gives back is neither less than none nor endless.
  field("baseColor", std::format("max({}, 0.0)", out.input("baseColor", 3)));
  field("metalness", number("metalness"));
  field("roughness", number("roughness"));
  field("diffuseRoughness", number("diffuseRoughness"));
  field("specularWeight", number("specularWeight"));
  field("specularIor", out.input("specularIor", 1));
  field("specularColor",
        std::format("max({}, 0.0)", out.input("specularColor", 3)));
  field("coatWeight", number("coatWeight"));
  field("coatRoughness", number("coatRoughness"));
  field("coatIor", out.input("coatIor", 1));
  field("coatDarkening", number("coatDarkening"));
  field("coatColor", std::format("saturate({})", out.input("coatColor", 3)));
  field("filmWeight", number("thinFilmWeight"));
  // In nanometres there.
  field("filmThickness", std::format("max({}, 0.0) * 1000.0",
                                     out.input("thinFilmThickness", 1)));
  field("filmIor", out.input("thinFilmIor", 1));
  field("fuzzWeight", number("fuzzWeight"));
  field("fuzzColor", std::format("max({}, 0.0)", out.input("fuzzColor", 3)));
  field("fuzzRoughness", number("fuzzRoughness"));
  // The way of the texture is only asked for where it is seen.
  const auto along = [&](const char *anisotropy, float much,
                         const char *tangent) -> std::string {
    if (!out.wired(anisotropy) && much <= 0.0f)
      return "float3(1.0, 0.0, 0.0)";
    return out.wired(tangent) ? out.input(tangent, 3)
                              : "phGraphAlongTexture(at)[0]";
  };
  field("anisotropy", number("anisotropy"));
  field("tangent", along("anisotropy", _anisotropy, "tangent"));
  field("coatAnisotropy", number("coatAnisotropy"));
  field("coatTangent", along("coatAnisotropy", _coatAnisotropy, "coatTangent"));
  field("retroreflection", number("retroreflection"));
  // Which way light goes on inside, as how much of it comes out on the far
  // side.
  const std::string through =
      std::format("saturate(0.5 + 0.5 * ({}))",
                  out.input("subsurfaceScatterAnisotropy", 1));
  field("thin", _thinWalled ? number("subsurfaceWeight") : "0.0");
  field("thinColor", _thinWalled ? std::format("saturate({})",
                                               out.input("subsurfaceColor", 3))
                                 : "(float3)0.0");
  field("thinThrough", _thinWalled ? through : "0.0");
  field("occlusion", number("occlusion"));
  field("normal", normal);
  field("coatNormal",
        out.wired("coatNormal") ? facing("coatNormal") : "surface.normal");
  field("emission", emission);
  // Another shader each, so by what the graph says and not by what a pixel has.
  // What light goes through it does not come out of beside, too.
  const auto positive = [&](const char *name, int width) {
    return std::format("max({}, 0.0)", out.input(name, width));
  };
  if (out.wired("transmissionWeight") || _transmissionWeight > 0.0f) {
    out.usesThrough();
    field("transmission", number("transmissionWeight"));
    field("pane", _thinWalled ? "1.0" : "0.0");
    out.line(std::format(
        "return phGraphThrough(at, surface, saturate({}), {}, {}, "
        "{} / max({}, 1.0), alpha);",
        out.input("transmissionColor", 3), positive("transmissionDepth", 1),
        positive("thickness", 1), number("transmissionDispersionScale"),
        out.input("transmissionDispersionAbbeNumber", 1)));
    return;
  }
  if (!_thinWalled &&
      (out.wired("subsurfaceWeight") || _subsurfaceWeight > 0.0f)) {
    out.usesScattering();
    field("subsurface", number("subsurfaceWeight"));
    field("subsurfaceThrough",
          std::format("{} * {}", number("subsurfaceTranslucency"), through));
    field("thickness", positive("thickness", 1));
    out.line(std::format(
        "return phGraphScattering(at, surface, saturate({}), {} * {}, alpha);",
        out.input("subsurfaceColor", 3), positive("subsurfaceRadius", 1),
        positive("subsurfaceRadiusScale", 3)));
    return;
  }
  const std::string seen = out.local("seen");
  out.line(std::format("const float3 {} = phFogged(phShadePbr(surface, "
                       "at.drawn, at.view), at.drawn);",
                       seen));
  out.line(
      std::format("return phBlended({}, phShine, at.drawn, alpha);", seen));
}

PH_REGISTRATION {
  // A number from none to all of it.
  const auto part = [](auto &&type) -> decltype(auto) {
    return type.meta(PhMeta::Min, 0.0)
        .meta(PhMeta::Max, 1.0)
        .meta(PhMeta::Step, 0.01);
  };
  PhType<PhShaderSurfaceNode> type("ShaderSurfaceNode");
  type.module("ShaderGraph")
      .constructor<>()
      .base<PhShaderOutputNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Description,
                "What the graph comes to: the surface a material shows. An "
                "input with nothing wired in is the property of its name.")
      .beginEnum<PhShaderSurfaceNode::Shading>("ShaderSurfaceShading")
      .value("Unlit", PhShaderSurfaceNode::Shading::Unlit)
      .value("Pbr", PhShaderSurfaceNode::Shading::Pbr)
      .value("Custom", PhShaderSurfaceNode::Shading::Custom)
      .endEnum()
      .property("shading", &PhShaderSurfaceNode::shading,
                &PhShaderSurfaceNode::setShading)
      .meta(PhMeta::Description,
            "Pbr is lit by the scene as the PBR material is. Unlit shows the "
            "base colour and the emission as they are. Custom is lit as what "
            "is wired into its lighting says, worked out for each light (the "
            "Light node) and added up; to that comes the base colour in the "
            "light from all round, and the emission. With nothing wired in "
            "it is matt.")
      .property("baseColor", &PhShaderSurfaceNode::baseColor,
                &PhShaderSurfaceNode::setBaseColor)
      .meta(PhMeta::Description, "Linear, as every colour in the graph.");
  part(type.property("opacity", &PhShaderSurfaceNode::opacity,
                     &PhShaderSurfaceNode::setOpacity))
      .meta(PhMeta::Description,
            "Seen by a material that is transparent or has an alpha cutoff. "
            "Where a cutoff leaves holes its shadow has them, too, unless the "
            "opacity goes by the camera; one that is transparent casts that of "
            "the whole mesh.");
  part(type.property("metalness", &PhShaderSurfaceNode::metalness,
                     &PhShaderSurfaceNode::setMetalness));
  part(type.property("roughness", &PhShaderSurfaceNode::roughness,
                     &PhShaderSurfaceNode::setRoughness));
  part(type.property("occlusion", &PhShaderSurfaceNode::occlusion,
                     &PhShaderSurfaceNode::setOcclusion));
  type.property("emission", &PhShaderSurfaceNode::emission,
                &PhShaderSurfaceNode::setEmission)
      .property("emissionLuminance", &PhShaderSurfaceNode::emissionLuminance,
                &PhShaderSurfaceNode::setEmissionLuminance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How bright the emission is; it multiplies.");
  part(type.property("specularWeight", &PhShaderSurfaceNode::specularWeight,
                     &PhShaderSurfaceNode::setSpecularWeight));
  type.property("specularIor", &PhShaderSurfaceNode::specularIor,
                &PhShaderSurfaceNode::setSpecularIor)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3.0)
      .property("specularColor", &PhShaderSurfaceNode::specularColor,
                &PhShaderSurfaceNode::setSpecularColor)
      .meta(PhMeta::Description,
            "Tints what a surface that is no metal mirrors. A metal's has the "
            "base colour, and this towards its edges.");
  part(type.property("diffuseRoughness", &PhShaderSurfaceNode::diffuseRoughness,
                     &PhShaderSurfaceNode::setDiffuseRoughness))
      .meta(PhMeta::Description,
            "How dusty it is: flatter towards its edges, as clay and the moon "
            "are.");
  part(type.property("coatWeight", &PhShaderSurfaceNode::coatWeight,
                     &PhShaderSurfaceNode::setCoatWeight))
      .meta(PhMeta::Description,
            "How much of the surface a clear layer covers, as on car paint and "
            "lacquer. With no coat normal wired in it is as uneven as what is "
            "below it; the Geometry node's normal makes it smooth.");
  part(type.property("coatRoughness", &PhShaderSurfaceNode::coatRoughness,
                     &PhShaderSurfaceNode::setCoatRoughness));
  type.property("coatIor", &PhShaderSurfaceNode::coatIor,
                &PhShaderSurfaceNode::setCoatIor)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3.0)
      .meta(PhMeta::Description,
            "The coat's index of refraction: the higher, the more it mirrors. "
            "The nearer the specular ior is to it, the less shows of the "
            "highlight below.");
  part(type.property("coatDarkening", &PhShaderSurfaceNode::coatDarkening,
                     &PhShaderSurfaceNode::setCoatDarkening))
      .meta(PhMeta::Description,
            "How much darker and deeper in colour what is below the coat is, "
            "as wood that is varnished: the coat throws light back down at it. "
            "1 is as it is in nature.");
  type.property("coatColor", &PhShaderSurfaceNode::coatColor,
                &PhShaderSurfaceNode::setCoatColor)
      .meta(PhMeta::Description,
            "Tints what is seen through the coat, as candy paint and varnish "
            "do. What the coat mirrors stays white.");
  part(type.property("coatAnisotropy", &PhShaderSurfaceNode::coatAnisotropy,
                     &PhShaderSurfaceNode::setCoatAnisotropy))
      .meta(PhMeta::Description,
            "Draws out what the coat mirrors, along the coat tangent; as the "
            "anisotropy does for what is below it.");
  part(type.property("thinFilmWeight", &PhShaderSurfaceNode::thinFilmWeight,
                     &PhShaderSurfaceNode::setThinFilmWeight))
      .meta(PhMeta::Description,
            "How much of the surface a film covers that is about as thin as "
            "light's waves are long: soap, oil on water, tempered steel. Its "
            "colours change with the angle. It lies below the coat.");
  type.property("thinFilmThickness", &PhShaderSurfaceNode::thinFilmThickness,
                &PhShaderSurfaceNode::setThinFilmThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "um")
      .meta(PhMeta::Description,
            "In thousandths of a millimetre; a noise wired in makes the bands "
            "of oil. The colours are strongest from about 0.1 to 0.8.")
      .property("thinFilmIor", &PhShaderSurfaceNode::thinFilmIor,
                &PhShaderSurfaceNode::setThinFilmIor)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3.0)
      .meta(PhMeta::Description, "The film's index of refraction.");
  part(type.property("anisotropy", &PhShaderSurfaceNode::anisotropy,
                     &PhShaderSurfaceNode::setAnisotropy))
      .meta(PhMeta::Description,
            "Draws highlights and reflections out along the tangent, as on "
            "brushed metal, hair and satin. With no tangent wired in that is "
            "the way the texture's picture goes to the right (the Tangent "
            "node); a Rotate About Axis turns it about the normal.");
  part(type.property("retroreflection", &PhShaderSurfaceNode::retroreflection,
                     &PhShaderSurfaceNode::setRetroreflection))
      .meta(PhMeta::Description,
            "How much of what it mirrors goes back to where the light came "
            "from, as from road signs and marking tape: bright to an eye "
            "beside the lamp and dark to all others.");
  part(type.property("fuzzWeight", &PhShaderSurfaceNode::fuzzWeight,
                     &PhShaderSurfaceNode::setFuzzWeight))
      .meta(PhMeta::Description,
            "How much of the surface short fibres cover, as on velvet and "
            "felt, or dust. They catch the light where it turns away.");
  type.property("fuzzColor", &PhShaderSurfaceNode::fuzzColor,
                &PhShaderSurfaceNode::setFuzzColor);
  part(type.property("fuzzRoughness", &PhShaderSurfaceNode::fuzzRoughness,
                     &PhShaderSurfaceNode::setFuzzRoughness))
      .meta(PhMeta::Description,
            "How far in from the edges the fibres are seen: low for the thin "
            "rim of satin, high for felt.");
  part(type.property("transmissionWeight",
                     &PhShaderSurfaceNode::transmissionWeight,
                     &PhShaderSurfaceNode::setTransmissionWeight))
      .meta(PhMeta::Description,
            "How much of the light goes through, as through glass and water, "
            "in place of being scattered back: what is behind it shows, bent "
            "by the specular ior and blurred by the roughness. A material "
            "whose graph has this is drawn with the transparent ones. Other "
            "such surfaces are not seen through it.");
  type.property("transmissionColor", &PhShaderSurfaceNode::transmissionColor,
                &PhShaderSurfaceNode::setTransmissionColor)
      .meta(PhMeta::Description,
            "What is left of white light that has gone the transmission depth "
            "inside, or all the way when that is 0.")
      .property("transmissionDepth", &PhShaderSurfaceNode::transmissionDepth,
                &PhShaderSurfaceNode::setTransmissionDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "In metres: thicker glass than that is darker, thinner is "
            "lighter. 0 colours it alike however thick it is.");
  part(type.property("transmissionDispersionScale",
                     &PhShaderSurfaceNode::transmissionDispersionScale,
                     &PhShaderSurfaceNode::setTransmissionDispersionScale))
      .meta(PhMeta::Description,
            "How far red, green and blue go apart as the light is bent, which "
            "gives what is behind coloured rims: prisms, crystal, gems.");
  type.property("transmissionDispersionAbbeNumber",
                &PhShaderSurfaceNode::transmissionDispersionAbbeNumber,
                &PhShaderSurfaceNode::setTransmissionDispersionAbbeNumber)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "The lower, the further apart they go. Window glass has about 60, "
            "diamond 55, flint glass 30.")
      .property("thickness", &PhShaderSurfaceNode::thickness,
                &PhShaderSurfaceNode::setThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far light goes inside before it comes out again, in metres. "
            "0 is a pane so thin that nothing behind it moves. Also how thick "
            "what light goes into is, where no shadow of the light says it.")
      .property("thinWalled", &PhShaderSurfaceNode::thinWalled,
                &PhShaderSurfaceNode::setThinWalled)
      .meta(PhMeta::Description,
            "The mesh is a sheet with air behind it: a leaf, paper, a curtain, "
            "a window, a bubble. With a subsurface weight light from behind "
            "shines through it; with a transmission weight it bends nothing "
            "and mirrors on both its sides. The material is usually "
            "double-sided as well.");
  part(type.property("subsurfaceWeight", &PhShaderSurfaceNode::subsurfaceWeight,
                     &PhShaderSurfaceNode::setSubsurfaceWeight))
      .meta(PhMeta::Description,
            "How much of the light goes in and comes out again beside, as with "
            "skin, wax and marble. What is transparent or lets light through "
            "does not have it.");
  type.property("subsurfaceColor", &PhShaderSurfaceNode::subsurfaceColor,
                &PhShaderSurfaceNode::setSubsurfaceColor)
      .meta(PhMeta::Description, "What comes out again of white light.")
      .property("subsurfaceRadius", &PhShaderSurfaceNode::subsurfaceRadius,
                &PhShaderSurfaceNode::setSubsurfaceRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far light goes inside, in metres; a few millimetres to a "
            "centimetre for skin.")
      .property("subsurfaceRadiusScale",
                &PhShaderSurfaceNode::subsurfaceRadiusScale,
                &PhShaderSurfaceNode::setSubsurfaceRadiusScale)
      .meta(PhMeta::Description,
            "How much of that each colour goes: red the furthest in skin.")
      .property("subsurfaceScatterAnisotropy",
                &PhShaderSurfaceNode::subsurfaceScatterAnisotropy,
                &PhShaderSurfaceNode::setSubsurfaceScatterAnisotropy)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Which way light goes on inside: at 1 all of it on to the far "
            "side, at -1 all of it back, at 0 half and half. Seen where it is "
            "thin walled or has a subsurface translucency.");
  part(type.property("subsurfaceTranslucency",
                     &PhShaderSurfaceNode::subsurfaceTranslucency,
                     &PhShaderSurfaceNode::setSubsurfaceTranslucency))
      .meta(PhMeta::Description,
            "How much a light behind it glows through, as through ears, wax "
            "and grapes. The thinner it is against the subsurface radius, the "
            "more: a light that casts shadows knows how thick it is, for all "
            "others the thickness says it.");
  type.property("offset", &PhShaderSurfaceNode::offset,
                &PhShaderSurfaceNode::setOffset)
      .meta(PhMeta::Description,
            "How far each vertex of the mesh moves, in metres along the axes "
            "of the world, and its shadow with it: the normal times a height "
            "pushes the surface out. A mesh bends no finer than its vertices "
            "are; a Subdivide modifier gives it more.")
      .property("maxOffset", &PhShaderSurfaceNode::maxOffset,
                &PhShaderSurfaceNode::setMaxOffset)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "The offset is cut to this length, in metres. A sun's shadows "
            "leave room for all of it, so more than is needed makes them "
            "coarser.");
}
