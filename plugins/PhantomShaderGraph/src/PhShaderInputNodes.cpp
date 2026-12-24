#include "PhShaderInputNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

namespace {

// The value a node is: written into the shader, or a material's to set.
std::string valueOf(PhShaderWriter &out, const PhShaderValueNode &node,
                    const char *type, const std::array<float, 4> &value) {
  return node.parameter().empty()
             ? phShaderLiteral(value, phShaderWidth(type))
             : out.parameter(node.parameter(), type, node.description(), value);
}

} // namespace

PhShaderFloatNode::PhShaderFloatNode() {
  setName("Float");
  addOutput("out", "float");
}
void PhShaderFloatNode::write(PhShaderWriter &out) const {
  out.set("out", 1, valueOf(out, *this, "float", {_value}));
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
          std::format("at.uv * ({}) + ({})", out.input("tiling", 2),
                      out.input("offset", 2)));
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
                &PhShaderFloatNode::setValue);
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
      .property("offset", &PhShaderUvNode::offset, &PhShaderUvNode::setOffset);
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
