#include "PhShaderColorNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderHsvNode::PhShaderHsvNode() {
  setName("Hue Saturation Value");
  addInput("color", "float4");
  addInput("hue", "float");
  addInput("saturation", "float");
  addInput("value", "float");
  addOutput("color", "float4");
  addOutput("hue", "float");
  addOutput("saturation", "float");
  addOutput("value", "float");
}
void PhShaderHsvNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  const std::string hsv = out.local("hsv");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  out.line(std::format("float3 {} = phGraphChangeHsv(phGraphToHsv({}.rgb), {}, "
                       "{}, {});",
                       hsv, color, out.input("hue", 1),
                       out.input("saturation", 1), out.input("value", 1)));
  out.set("color", 4,
          std::format("float4(phGraphFromHsv({}), {}.a)", hsv, color));
  out.set("hue", 1, hsv + ".x * 360.0");
  out.set("saturation", 1, hsv + ".y");
  out.set("value", 1, hsv + ".z");
}

PH_REGISTRATION {
  PhType<PhShaderHsvNode>("ShaderHsvNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Changes a colour's hue, saturation and value, and gives what "
                "they come to: hue from 0 to 360, the others from 0 to 1. Of "
                "a red, the hue put in is the hue that comes out.")
      .property("color", &PhShaderHsvNode::color, &PhShaderHsvNode::setColor)
      .property("hue", &PhShaderHsvNode::hue, &PhShaderHsvNode::setHue)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, -180.0)
      .meta(PhMeta::Max, 180.0)
      .meta(PhMeta::Description, "Added to the colour's own.")
      .property("saturation", &PhShaderHsvNode::saturation,
                &PhShaderHsvNode::setSaturation)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "Times the colour's own: 0 is a grey.")
      .property("value", &PhShaderHsvNode::value, &PhShaderHsvNode::setValue)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "Times the colour's own: 0 is black.");
}
