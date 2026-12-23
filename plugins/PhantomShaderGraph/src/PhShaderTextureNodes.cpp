#include "PhShaderTextureNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

PhShaderTextureNode::PhShaderTextureNode() {
  setName("Texture");
  addInput("uv", "float2");
  addOutput("color", "float4");
  addOutput("r", "float");
  addOutput("g", "float");
  addOutput("b", "float");
  addOutput("a", "float");
}
void PhShaderTextureNode::write(PhShaderWriter &out) const {
  const int slot = out.texture(_texture, _description);
  if (slot < 0)
    return;
  out.set(
      "color", 4,
      std::format("{}({}, {})",
                  _content == Content::Color ? "phGraphColor" : "phGraphData",
                  out.texel(slot, out.uv()), slot));
  for (const char *channel : {"r", "g", "b", "a"})
    out.set(channel, 1, std::format("{}.{}", out.local("out_color"), channel));
}

PhShaderNormalMapNode::PhShaderNormalMapNode() {
  setName("Normal Map");
  addInput("uv", "float2");
  addInput("strength", "float");
  addOutput("normal", "float3");
}
void PhShaderNormalMapNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the pixels beside the one it is at");
  const int slot = out.texture(_texture, _description);
  if (slot < 0)
    return;
  const std::string uv = out.local("uv");
  out.line(std::format("float2 {} = {};", uv, out.uv()));
  // Sampled whether it is there or not: a sample behind a branch has no
  // derivatives to pick a mip by.
  const std::string sampled = out.local("sampled");
  out.line(std::format("float3 {} = {}.xyz;", sampled, out.texel(slot, uv)));
  out.set("normal", 3,
          std::format("phGraphHasTexture({}) ? phGraphNormalMap(at, {}, {}, "
                      "{}) : at.normal",
                      slot, uv, sampled, out.input("strength", 1)));
}

PhShaderNoiseNode::PhShaderNoiseNode() {
  setName("Noise");
  addInput("position", kAny);
  addInput("scale", "float");
  addOutput("out", "float");
}
void PhShaderNoiseNode::setOctaves(int v) {
  change(_octaves, std::clamp(v, 1, 8), "octaves");
}
void PhShaderNoiseNode::write(PhShaderWriter &out) const {
  const std::string position =
      out.wired("position") ? out.input("position", 3) : "at.position";
  out.set("out", 1,
          std::format("phGraphNoise(({}) * ({}), {})", position,
                      out.input("scale", 1), _octaves));
}

PhShaderCheckerNode::PhShaderCheckerNode() {
  setName("Checker");
  addInput("uv", "float2");
  addInput("scale", "float");
  addOutput("out", "float");
}
void PhShaderCheckerNode::write(PhShaderWriter &out) const {
  out.set("out", 1,
          std::format("{}(({}) * ({}))",
                      out.inOffset() ? "phGraphHardChecker" : "phGraphChecker",
                      out.uv(), out.input("scale", 1)));
}

PhShaderGradientNode::PhShaderGradientNode() {
  setName("Gradient");
  addInput("uv", "float2");
  addInput("from", "float4");
  addInput("to", "float4");
  addInput("angle", "float");
  addOutput("color", "float4");
  addOutput("amount", "float");
}
void PhShaderGradientNode::write(PhShaderWriter &out) const {
  const char *function = "phGraphLinear";
  if (_shape == Shape::Radial)
    function = "phGraphRadial";
  else if (_shape == Shape::Angular)
    function = "phGraphAngular";
  out.set("amount", 1,
          _shape == Shape::Radial
              ? std::format("{}({})", function, out.uv())
              : std::format("{}({}, {})", function, out.uv(),
                            out.input("angle", 1)));
  out.set("color", 4,
          std::format("lerp({}, {}, {})", out.input("from", 4),
                      out.input("to", 4), out.local("out_amount")));
}

PH_REGISTRATION {
  constexpr const char *kName = "The name materials and layers set the texture "
                                "by. Nodes of the same name read the "
                                "same texture.";
  PhType<PhShaderTextureNode>("ShaderTextureNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A texture each material or layer sets for itself; white in "
                "one that does not. Read at the pixel's own UV when none is "
                "wired in.")
      .beginEnum<PhShaderTextureNode::Content>("ShaderTextureContent")
      .value("Color", PhShaderTextureNode::Content::Color)
      .value("Data", PhShaderTextureNode::Content::Data)
      .endEnum()
      .property("texture", &PhShaderTextureNode::texture,
                &PhShaderTextureNode::setTexture)
      .meta(PhMeta::Description, kName)
      .property("description", &PhShaderTextureNode::description,
                &PhShaderTextureNode::setDescription)
      .property("content", &PhShaderTextureNode::content,
                &PhShaderTextureNode::setContent)
      .meta(PhMeta::Description,
            "Color is a picture, read as the colours of the graph are: "
            "linear in a material, as seen on screen in a layer. Data is "
            "numbers as they are: roughness, a mask, a height.");
  PhType<PhShaderNormalMapNode>("ShaderNormalMapNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "The world normal a tangent-space normal map gives, for the "
                "Surface's normal. The mesh's own in a material that sets no "
                "map.")
      .property("texture", &PhShaderNormalMapNode::texture,
                &PhShaderNormalMapNode::setTexture)
      .meta(PhMeta::Description, kName)
      .property("description", &PhShaderNormalMapNode::description,
                &PhShaderNormalMapNode::setDescription)
      .property("strength", &PhShaderNormalMapNode::strength,
                &PhShaderNormalMapNode::setStrength);
  PhType<PhShaderNoiseNode>("ShaderNoiseNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "Smooth random numbers from 0 to 1 all through space, at the "
                "position wired in or else the pixel's: in the world, or on "
                "a layer, whose height is 1.")
      .property("scale", &PhShaderNoiseNode::scale,
                &PhShaderNoiseNode::setScale)
      .property("octaves", &PhShaderNoiseNode::octaves,
                &PhShaderNoiseNode::setOctaves)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Description, "Layers of ever finer detail; each costs.");
  PhType<PhShaderCheckerNode>("ShaderCheckerNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "0 and 1 in turn, square by square: `scale` squares along the "
                "UV map or the layer. Mix two colours by it.")
      .property("scale", &PhShaderCheckerNode::scale,
                &PhShaderCheckerNode::setScale);
  PhType<PhShaderGradientNode>("ShaderGradientNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "From one colour to another across the UV map or the layer, "
                "and how far along the pixel is: 0 to 1.")
      .beginEnum<PhShaderGradientNode::Shape>("ShaderGradientShape")
      .value("Linear", PhShaderGradientNode::Shape::Linear)
      .value("Radial", PhShaderGradientNode::Shape::Radial)
      .value("Angular", PhShaderGradientNode::Shape::Angular)
      .endEnum()
      .property("shape", &PhShaderGradientNode::shape,
                &PhShaderGradientNode::setShape)
      .meta(PhMeta::Description,
            "Linear goes from edge to edge, Radial from the centre to the top "
            "and bottom edges, Angular once around the centre.")
      .property("from", &PhShaderGradientNode::from,
                &PhShaderGradientNode::setFrom)
      .property("to", &PhShaderGradientNode::to, &PhShaderGradientNode::setTo)
      .property("angle", &PhShaderGradientNode::angle,
                &PhShaderGradientNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Which way Linear goes, or where Angular starts: 0 is to the "
            "right, 90 up. Radial has none.");
}
