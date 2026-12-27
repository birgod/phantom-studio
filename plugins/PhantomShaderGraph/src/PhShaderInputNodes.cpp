#include "PhShaderInputNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>
#include <sstream>
#include <utility>
#include <vector>

namespace {

// The value a node is: written into the shader, or a material's to set.
std::string valueOf(PhShaderWriter &out, const PhShaderValueNode &node,
                    const char *type, const std::array<float, 4> &value) {
  return node.parameter().empty()
             ? phShaderLiteral(value, phShaderWidth(type))
             : out.parameter({.name = node.parameter(),
                              .type = type,
                              .description = node.description(),
                              .value = value});
}

std::vector<std::string> linesOf(const std::string &text) {
  std::vector<std::string> lines;
  std::istringstream from(text);
  for (std::string line; std::getline(from, line);)
    if (!line.empty())
      lines.push_back(std::move(line));
  return lines;
}

} // namespace

PhShaderFloatNode::PhShaderFloatNode() {
  setName("Float");
  addOutput("out", "float");
}
void PhShaderFloatNode::write(PhShaderWriter &out) const {
  if (parameter().empty())
    return out.set("out", 1, phShaderLiteral({_value}, 1));
  out.set("out", 1,
          out.parameter({.name = parameter(),
                         .type = "float",
                         .description = description(),
                         .value = {_value},
                         .min = std::min(_min, _max),
                         .max = std::max(_min, _max)}));
}

PhShaderBoolNode::PhShaderBoolNode() {
  setName("Bool");
  addOutput("out", "float");
}
void PhShaderBoolNode::write(PhShaderWriter &out) const {
  out.set("out", 1, valueOf(out, *this, "bool", {_value ? 1.0f : 0.0f}));
}

PhShaderChoiceNode::PhShaderChoiceNode() {
  setName("Choice");
  addOutput("out", "float");
}
std::string PhShaderChoiceNode::valueOptions() const {
  std::string options;
  int index = 0;
  for (const std::string &name : linesOf(_choices))
    options += std::format("{}\t{}\n", index++, name);
  return options;
}
void PhShaderChoiceNode::write(PhShaderWriter &out) const {
  PhShaderGraphParameter asked{
      .name = parameter(), .type = "float", .description = description()};
  for (const std::string &name : linesOf(_choices))
    asked.choices.push_back({name, static_cast<float>(asked.choices.size())});
  if (asked.choices.empty())
    return out.fail("There is nothing to choose from: a name a line");
  asked.value[0] = static_cast<float>(
      std::clamp(_value, 0, static_cast<int>(asked.choices.size()) - 1));
  out.set("out", 1,
          asked.name.empty() ? phShaderLiteral(asked.value, 1)
                             : out.parameter(asked));
}

PhShaderVector2Node::PhShaderVector2Node() {
  setName("Vector 2");
  addOutput("out", "float2");
}
void PhShaderVector2Node::write(PhShaderWriter &out) const {
  out.set("out", 2, valueOf(out, *this, "float2", {_value.x(), _value.y()}));
}

PhShaderVector3Node::PhShaderVector3Node() {
  setName("Vector 3");
  addOutput("out", "float3");
}
void PhShaderVector3Node::write(PhShaderWriter &out) const {
  out.set("out", 3,
          valueOf(out, *this, "float3", {_value.x(), _value.y(), _value.z()}));
}

PhShaderVector4Node::PhShaderVector4Node() {
  setName("Vector 4");
  addOutput("out", "float4");
}
void PhShaderVector4Node::write(PhShaderWriter &out) const {
  out.set("out", 4,
          valueOf(out, *this, "float4",
                  {_value.x(), _value.y(), _value.z(), _value.w()}));
}

PhShaderColorNode::PhShaderColorNode() {
  setName("Color");
  addOutput("color", "float4");
  addOutput("alpha", "float");
}
void PhShaderColorNode::write(PhShaderWriter &out) const {
  const std::string value =
      valueOf(out, *this, "color", {_value.r, _value.g, _value.b, _value.a});
  out.set("color", 4, value);
  out.set("alpha", 1, value + ".a");
}

PhShaderTimeNode::PhShaderTimeNode() {
  setName("Time");
  addInput("speed", "float");
  addOutput("time", "float");
  addOutput("sine", "float");
  addOutput("cosine", "float");
}
void PhShaderTimeNode::write(PhShaderWriter &out) const {
  out.usesTime();
  const std::string time =
      std::format("phGraphTime() * ({})", out.input("speed", 1));
  out.set("time", 1, time);
  out.set("sine", 1, std::format("sin({})", time));
  out.set("cosine", 1, std::format("cos({})", time));
}

PhShaderUvNode::PhShaderUvNode() {
  setName("UV");
  addInput("tiling", "float2");
  addInput("offset", "float2");
  addOutput("uv", "float2");
}
void PhShaderUvNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("{} * ({}) + ({})",
                      _uvSet == 1 ? out.secondUv() : "at.uv",
                      out.input("tiling", 2), out.input("offset", 2)));
}

PhShaderGeometryNode::PhShaderGeometryNode() {
  setName("Geometry");
  addOutput("position", "float3");
  addOutput("normal", "float3");
  addOutput("vertexColor", "float4");
}
void PhShaderGeometryNode::write(PhShaderWriter &out) const {
  out.set("position", 3, "at.position");
  out.set("normal", 3, "at.normal");
  out.set("vertexColor", 4, "at.color");
}

PhShaderCameraNode::PhShaderCameraNode() {
  setName("Camera");
  addOutput("position", "float3");
  addOutput("direction", "float3");
  addOutput("distance", "float");
}
void PhShaderCameraNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the camera");
  out.set("position", 3, "phCamera.xyz");
  out.set("direction", 3, "at.view");
  out.set("distance", 1, "distance(phCamera.xyz, at.drawn)");
}

PhShaderPixelWidthNode::PhShaderPixelWidthNode() {
  setName("Pixel Width");
  addInput("in", kAny);
  addOutput("out", kAny);
}
void PhShaderPixelWidthNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the pixels beside the one it is at");
  if (!out.wired("in"))
    return out.set("out", 1, "phGraphPixelSize(at.position)");
  const int width = out.widest({"in"});
  out.set("out", width,
          std::format("phGraphPixelWidth({})", out.input("in", width)));
}

PH_REGISTRATION {
  PhType<PhShaderFloatNode>("ShaderFloatNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description, "A number.")
      .property("value", &PhShaderFloatNode::value,
                &PhShaderFloatNode::setValue)
      .property("min", &PhShaderFloatNode::min, &PhShaderFloatNode::setMin)
      .meta(PhMeta::Description,
            "Of one with a parameter: from here to max is a slider where it "
            "is set. Both the same is no slider. Nothing is clamped.")
      .property("max", &PhShaderFloatNode::max, &PhShaderFloatNode::setMax)
      .meta(PhMeta::Description, "The slider's other end.");
  PhType<PhShaderBoolNode>("ShaderBoolNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "On or off: 1 or 0. With a parameter it is a switch where it "
                "is set. If chooses by it.")
      .property("value", &PhShaderBoolNode::value, &PhShaderBoolNode::setValue);
  PhType<PhShaderChoiceNode>("ShaderChoiceNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "One of a few by its name, as a number: 0 for the first. With "
                "a parameter it is a list where it is set. Choose takes it.")
      .property("choices", &PhShaderChoiceNode::choices,
                &PhShaderChoiceNode::setChoices)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description, "Their names, one a line.")
      .method("valueOptions", &PhShaderChoiceNode::valueOptions)
      .property("value", &PhShaderChoiceNode::value,
                &PhShaderChoiceNode::setValue)
      .meta(PhMeta::OptionsMethod, "valueOptions");
  PhType<PhShaderVector2Node>("ShaderVector2Node")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description, "Two numbers.")
      .property("value", &PhShaderVector2Node::value,
                &PhShaderVector2Node::setValue);
  PhType<PhShaderVector3Node>("ShaderVector3Node")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description, "Three numbers.")
      .property("value", &PhShaderVector3Node::value,
                &PhShaderVector3Node::setValue);
  PhType<PhShaderVector4Node>("ShaderVector4Node")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description, "Four numbers.")
      .property("value", &PhShaderVector4Node::value,
                &PhShaderVector4Node::setValue);
  PhType<PhShaderColorNode>("ShaderColorNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderValueNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "A colour: linear in a material, as seen on screen in "
                "a layer and of a particle.")
      .property("value", &PhShaderColorNode::value,
                &PhShaderColorNode::setValue);
  PhType<PhShaderTimeNode>("ShaderTimeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "Seconds, the same wherever it is read: they start over each "
                "hour. What reads it is redrawn all the time. For particles, "
                "those since their emitter began.")
      .property("speed", &PhShaderTimeNode::speed, &PhShaderTimeNode::setSpeed)
      .meta(PhMeta::Description, "How much faster than the clock.");
  PhType<PhShaderUvNode>("ShaderUvNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "Where the pixel is on the mesh's UV map, or across the "
                "layer: 0 to 1 from its top left. A particle has how far "
                "through its life it is, and a random number of its own.")
      .property("tiling", &PhShaderUvNode::tiling, &PhShaderUvNode::setTiling)
      .property("offset", &PhShaderUvNode::offset, &PhShaderUvNode::setOffset)
      .property("uvSet", &PhShaderUvNode::uvSet, &PhShaderUvNode::setUvSet)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Which of the mesh's texture coordinates: 0 the first, 1 the "
            "second, which only some models have, often for baked light. A "
            "mesh without them, a layer and a particle have the first for "
            "both.");
  PhType<PhShaderGeometryNode>("ShaderGeometryNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The surface at the pixel, in the world: where it is, which "
                "way it faces, and its vertex colour. Where the graph moves "
                "the vertices, the position is that before: what is made of it "
                "goes along. The normal is that before in the offset itself, "
                "and after it in all else.");
  PhType<PhShaderCameraNode>("ShaderCameraNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The camera that sees the pixel: where it is, the direction "
                "from the pixel to it, and how far.");
  PhType<PhShaderPixelWidthNode>("ShaderPixelWidthNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily,
                std::string(PhShaderGraphResource::kFamily) + " " +
                    PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "How much what is wired in changes from a pixel to the next. "
                "A line thinner than that breaks up into dots far away: draw "
                "it that wide and as much fainter. Wire in what the line is "
                "made of before any Fraction, which jumps. With nothing wired "
                "in, how wide the pixel is: in metres on a surface, the longer "
                "way of one seen at a slant, or in heights of the layer.");
}
