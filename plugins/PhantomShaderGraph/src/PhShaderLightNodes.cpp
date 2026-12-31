#include "PhShaderLightNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderLightNode::PhShaderLightNode() {
  setName("Light");
  addInput("normal", "float3");
  addOutput("color", "float3");
  addOutput("shadow", "float");
  addOutput("facing", "float");
  addOutput("highlight", "float");
  addOutput("direction", "float3");
}
void PhShaderLightNode::write(PhShaderWriter &out) const {
  if (!out.inLight())
    return out.fail("Only what goes into the lighting of a Surface whose "
                    "shading is Custom knows a light");
  const std::string normal =
      out.wired("normal")
          ? std::format("phGraphSeenNormal(at, phGraphNormalize({}, phShaded))",
                        out.input("normal", 3))
          : "phShaded";
  out.set("color", 3, "phLight.color");
  out.set("shadow", 1, "phLight.shadow");
  out.set("facing", 1, std::format("phGraphFacing(phLight, at, {})", normal));
  out.set("highlight", 1,
          std::format("phGraphHighlight(phLight, at, {})", normal));
  out.set("direction", 3, "phLight.direction");
}

PhShaderAmbientLightNode::PhShaderAmbientLightNode() {
  setName("Ambient Light");
  addInput("normal", "float3");
  addInput("roughness", "float");
  addInput("direction", "float3");
  addOutput("light", "float3");
  addOutput("mirrored", "float3");
  addOutput("open", "float");
}
void PhShaderAmbientLightNode::write(PhShaderWriter &out) const {
  if (!out.usesLight("the scene's light"))
    return;
  const std::string normal = out.local("normal");
  out.line(std::format(
      "const float3 {} = {};", normal,
      std::format("phGraphSeenNormal(at, {})",
                  out.wired("normal")
                      ? std::format("phGraphNormalize({}, at.normal)",
                                    out.input("normal", 3))
                      : "at.normal")));
  out.set("light", 3, std::format("phLightAround({})", normal));
  std::string way = std::format("reflect(-at.view, {})", normal);
  if (out.wired("direction"))
    way =
        std::format("phGraphNormalize({}, {})", out.input("direction", 3), way);
  out.set("mirrored", 3,
          std::format("phMirroredAround(at.drawn, {}, saturate({}))", way,
                      out.input("roughness", 1)));
  out.set("open", 1, "phAmbientOcclusion(at.drawn)");
}

PH_REGISTRATION {
  PhType<PhShaderLightNode>("ShaderLightNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Light")
      .typeMeta(PhMeta::Description,
                "One light of the scene. What it goes into is worked out for "
                "each of them and added up, so it can only go into the "
                "lighting of a Surface whose shading is Custom. color is its "
                "own there, as bright as it still is; shadow is 0 in the "
                "shadow and 1 in the light; facing is 1 where the surface "
                "looks at it, 0 from the side and below that away from it; "
                "highlight is 1 in the middle of its reflection, and a high "
                "Power of it makes that small. A matt surface is its colour "
                "times color, shadow and facing, where that is above 0; steps "
                "of facing are a cartoon's. The normal is the Surface's when "
                "none is wired in.");
  PhType<PhShaderAmbientLightNode>("ShaderAmbientLightNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Light")
      .typeMeta(PhMeta::Description,
                "The light that comes from no lamp: from all round onto the "
                "surface (light), and what of it the surface mirrors "
                "(mirrored), of the scene's environment or its ambient "
                "colour. A direction wired in is looked along in place of the "
                "mirror's, as from one that is bent. open is how much of it "
                "gets there, with an Ambient "
                "Occlusion in the scene. A Surface that is Pbr or Custom has "
                "the first in its colour already; this is for the emission.")
      .property("roughness", &PhShaderAmbientLightNode::roughness,
                &PhShaderAmbientLightNode::setRoughness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How blurred what is mirrored is.");
}
