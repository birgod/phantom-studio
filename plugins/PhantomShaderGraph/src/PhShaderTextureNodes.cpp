#include "PhShaderTextureNodes.hpp"

#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

namespace {

// The mesh's own unless something is wired in.
std::string uvOf(PhShaderWriter &out) {
  return out.wired("uv") ? out.input("uv", 2) : "at.uv";
}

std::string sample(int slot, const std::string &uv) {
  return std::format("phTexture{0}.Sample(phSampler{0}, {1})", slot, uv);
}

} // namespace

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
  std::string color = sample(slot, uvOf(out));
  if (_content == Content::Color)
    color = std::format("phGraphToLinear({}, {})", color, slot);
  out.set("color", 4, color);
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
  const int slot = out.texture(_texture, _description);
  if (slot < 0)
    return;
  const std::string uv = out.local("uv");
  out.line(std::format("float2 {} = {};", uv, uvOf(out)));
  // Sampled whether it is there or not: a sample behind a branch has no
  // derivatives to pick a mip by.
  const std::string sampled = out.local("sampled");
  out.line(std::format("float3 {} = {}.xyz;", sampled, sample(slot, uv)));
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
          std::format("phGraphChecker(({}) * ({}))", uvOf(out),
                      out.input("scale", 1)));
}

PH_REGISTRATION {
  constexpr const char *kName =
      "The name materials set the texture by. Nodes of the same name read the "
      "same texture.";
  PhType<PhShaderTextureNode>("ShaderTextureNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A texture each material sets for itself; white in one that "
                "does not. Read at the mesh's UV when none is wired in.")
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
            "Color is a picture, made linear as it is read. Data is numbers "
            "as they are: roughness, a mask, a height.");
  PhType<PhShaderNormalMapNode>("ShaderNormalMapNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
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
                "position wired in or else the pixel's in the world.")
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
                "UV map. Mix two colours by it.")
      .property("scale", &PhShaderCheckerNode::scale,
                &PhShaderCheckerNode::setScale);
}
