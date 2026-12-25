#include "PhShaderTextureNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

void PhShaderTexturedNode::addOutputs() {
  addOutput("color", "float4");
  addOutput("r", "float");
  addOutput("g", "float");
  addOutput("b", "float");
  addOutput("a", "float");
}
int PhShaderTexturedNode::slot(PhShaderWriter &out) const {
  return out.texture(_texture, _description);
}
void PhShaderTexturedNode::give(PhShaderWriter &out, int slot,
                                const std::string &sampled) const {
  out.set(
      "color", 4,
      std::format("{}({}, {})",
                  _content == Content::Color ? "phGraphColor" : "phGraphData",
                  sampled, slot));
  for (const char *channel : {"r", "g", "b", "a"})
    out.set(channel, 1, std::format("{}.{}", out.local("out_color"), channel));
}

PhShaderTextureNode::PhShaderTextureNode() {
  setName("Texture");
  addInput("uv", "float2");
  addInput("level", "float");
  addInput("bias", "float");
  addOutputs();
}
void PhShaderTextureNode::write(PhShaderWriter &out) const {
  const int from = slot(out);
  if (from < 0)
    return;
  PhShaderWriter::Level level;
  if (out.wired("level"))
    level.level = out.input("level", 1);
  else if (out.wired("bias") || _bias != 0.0f)
    level.bias = std::format("clamp({}, -15.0, 15.0)", out.input("bias", 1));
  give(out, from, out.texel(from, out.uv(), level));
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

PhShaderCurlNoiseNode::PhShaderCurlNoiseNode() {
  setName("Curl Noise");
  addInput("position", kAny);
  addInput("scale", "float");
  addInput("speed", "float");
  addInput("strength", "float");
  addOutput("out", "float3");
}
void PhShaderCurlNoiseNode::write(PhShaderWriter &out) const {
  const std::string position =
      out.wired("position") ? out.input("position", 3) : "at.position";
  std::string moved = "0.0";
  if (out.wired("speed") || _speed != 0.0f) {
    out.usesTime();
    moved = std::format("phGraphTime() * ({})", out.input("speed", 1));
  }
  out.set("out", 3,
          std::format("curl(({}) * ({}), {}) * ({})", position,
                      out.input("scale", 1), moved, out.input("strength", 1)));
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
                      out.hasPixels() ? "phGraphChecker" : "phGraphHardChecker",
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

PhShaderGradientMapNode::PhShaderGradientMapNode() {
  setName("Gradient Map");
  addInput("amount", "float");
  addOutput("color", "float4");
  addOutput("alpha", "float");
}
void PhShaderGradientMapNode::write(PhShaderWriter &out) const {
  const auto literal = [](const PhColor &color) {
    return phShaderLiteral({color.r, color.g, color.b, color.a}, 4);
  };
  const auto &stops = _gradient.stops();
  const std::string along = out.local("along");
  const std::string color = out.local("color");
  out.line(std::format("float {} = {};", along,
                       out.wired("amount") ? out.input("amount", 1)
                                           : std::string("at.uv.x")));
  out.line(std::format("float4 {} = {};", color,
                       literal(stops.empty() ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                                             : stops.front().color)));
  // Each over those before it. Two at one place are a hard edge.
  for (size_t i = 1; i < stops.size(); ++i) {
    const float before = stops[i - 1].position;
    out.line(std::format(
        "{0} = lerp({0}, {1}, saturate(({2} - {3}) / {4}));", color,
        literal(stops[i].color), along, phShaderLiteral({before}, 1),
        phShaderLiteral({std::max(stops[i].position - before, 1e-6f)}, 1)));
  }
  out.set("color", 4, color);
  out.set("alpha", 1, color + ".a");
}

PH_REGISTRATION {
  constexpr const char *kName = "The name materials and layers set the texture "
                                "by. Nodes of the same name read the "
                                "same texture.";
  PhType<PhShaderTexturedNode>("ShaderTexturedNode")
      .module("ShaderGraph")
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .beginEnum<PhShaderTexturedNode::Content>("ShaderTextureContent")
      .value("Color", PhShaderTexturedNode::Content::Color)
      .value("Data", PhShaderTexturedNode::Content::Data)
      .endEnum()
      .property("texture", &PhShaderTexturedNode::texture,
                &PhShaderTexturedNode::setTexture)
      .meta(PhMeta::Description, kName)
      .property("description", &PhShaderTexturedNode::description,
                &PhShaderTexturedNode::setDescription)
      .property("content", &PhShaderTexturedNode::content,
                &PhShaderTexturedNode::setContent)
      .meta(PhMeta::Description,
            "Color is a picture, read as the colours of the graph are: "
            "linear in a material, as seen on screen elsewhere. Data is "
            "numbers as they are: roughness, a mask, a height.");
  PhType<PhShaderTextureNode>("ShaderTextureNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderTexturedNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A texture each material or layer sets for itself; white in "
                "one that does not. Read at the pixel's own UV when none is "
                "wired in (UV says what a particle's is). A level wired in "
                "says which of its smaller copies is read, 0 the texture "
                "itself and each one after half as large: a blur, for one with "
                "mipmaps. Otherwise it is the one as fine as the pixels.")
      .property("bias", &PhShaderTextureNode::bias,
                &PhShaderTextureNode::setBias)
      .meta(PhMeta::Min, -4.0)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Description,
            "How many levels further than the one as fine as the pixels: "
            "above 0 is softer, below 0 sharper. Not with a level wired in, "
            "nor for a texture without mipmaps.");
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
                "position wired in or else the pixel's or the particle's: in "
                "the world, or on a layer, whose height is 1.")
      .property("scale", &PhShaderNoiseNode::scale,
                &PhShaderNoiseNode::setScale)
      .property("octaves", &PhShaderNoiseNode::octaves,
                &PhShaderNoiseNode::setOctaves)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Description, "Layers of ever finer detail; each costs.");
  PhType<PhShaderCurlNoiseNode>("ShaderCurlNoiseNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "Swirls all through space: which way they go at the position "
                "wired in, or else the pixel's or the particle's. They go "
                "round and never in or out, so what they carry neither bunches "
                "up nor thins out: smoke, dust, a current.")
      .property("scale", &PhShaderCurlNoiseNode::scale,
                &PhShaderCurlNoiseNode::setScale)
      .meta(PhMeta::Description, "How many swirls there are to a metre.")
      .property("speed", &PhShaderCurlNoiseNode::speed,
                &PhShaderCurlNoiseNode::setSpeed)
      .meta(PhMeta::Description, "How quickly they change; 0 is not at all.")
      .property("strength", &PhShaderCurlNoiseNode::strength,
                &PhShaderCurlNoiseNode::setStrength)
      .meta(PhMeta::Description, "What multiplies them.");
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
  PhType<PhShaderGradientMapNode>("ShaderGradientMapNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "The colour of a gradient of any number of them, at an amount "
                "from 0 to 1: a noise as fire, a brightness as heat. With "
                "nothing wired in, from left to right across the UV map or "
                "the layer.")
      .property("gradient", &PhShaderGradientMapNode::gradient,
                &PhShaderGradientMapNode::setGradient)
      .meta(PhMeta::Description,
            "The colours, as the Color node has them. Two at one place are a "
            "hard edge.");
}
