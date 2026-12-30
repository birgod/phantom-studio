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

PhShaderContrastNode::PhShaderContrastNode() {
  setName("Contrast");
  addInput("color", "float4");
  addInput("contrast", "float");
  addInput("pivot", "float");
  addOutput("color", "float4");
}
void PhShaderContrastNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  out.set("color", 4,
          std::format("float4(phGraphContrast({0}.rgb, {1}, {2}), {0}.a)",
                      color, out.input("contrast", 1), out.input("pivot", 1)));
}

PhShaderChannelMixerNode::PhShaderChannelMixerNode() {
  setName("Channel Mixer");
  addInput("color", "float4");
  addInput("red", "float3");
  addInput("green", "float3");
  addInput("blue", "float3");
  addOutput("color", "float4");
}
void PhShaderChannelMixerNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  out.set(
      "color", 4,
      std::format("float4(phGraphMixChannels({0}.rgb, {1}, {2}, {3}), {0}.a)",
                  color, out.input("red", 3), out.input("green", 3),
                  out.input("blue", 3)));
}

PhShaderColorCurvesNode::PhShaderColorCurvesNode() {
  setName("Color Curves");
  addInput("color", "float4");
  addInput("blacks", "float4");
  addInput("shadows", "float4");
  addInput("midtones", "float4");
  addInput("lights", "float4");
  addInput("whites", "float4");
  addOutput("color", "float4");
}
void PhShaderColorCurvesNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  std::string points;
  for (const char *point :
       {"blacks", "shadows", "midtones", "lights", "whites"})
    points += std::format(", ({}).rgb", out.input(point, 4));
  out.set(
      "color", 4,
      std::format("float4(phGraphCurves({0}.rgb{1}), {0}.a)", color, points));
}

PhShaderLutNode::PhShaderLutNode() {
  setName("LUT");
  addInput("color", "float4");
  addInput("amount", "float");
  addOutput("color", "float4");
}
void PhShaderLutNode::write(PhShaderWriter &out) const {
  const int slot = out.lut(_lut, _description);
  if (slot < 0)
    return;
  const std::string color = out.local("color");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  out.set("color", 4,
          std::format("float4(phGraphLookUp({}, {}, {}.rgb, {}), {}.a)",
                      PhShaderWriter::names(slot), slot, color,
                      out.input("amount", 1), color));
}

PhShaderWhiteBalanceNode::PhShaderWhiteBalanceNode() {
  setName("White Balance");
  addInput("color", "float4");
  addInput("temperature", "float");
  addInput("tint", "float");
  addOutput("color", "float4");
}
void PhShaderWhiteBalanceNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  out.line(std::format("float4 {} = {};", color, out.input("color", 4)));
  out.set("color", 4,
          std::format("float4(phGraphWhiteBalance({0}.rgb, {1}, {2}), {0}.a)",
                      color, out.input("temperature", 1),
                      out.input("tint", 1)));
}

PhShaderColorTemperatureNode::PhShaderColorTemperatureNode() {
  setName("Color Temperature");
  addInput("temperature", "float");
  addOutput("color", "float3");
}
void PhShaderColorTemperatureNode::write(PhShaderWriter &out) const {
  out.set("color", 3,
          std::format("phGraphFromLight(phGraphGlowColor({}))",
                      out.input("temperature", 1)));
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
  PhType<PhShaderContrastNode>("ShaderContrastNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Makes what is bright brighter and what is dark darker, or "
                "takes both back towards a grey.")
      .property("color", &PhShaderContrastNode::color,
                &PhShaderContrastNode::setColor)
      .property("contrast", &PhShaderContrastNode::contrast,
                &PhShaderContrastNode::setContrast)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "1 leaves the colour as it is, 0 is a grey.")
      .property("pivot", &PhShaderContrastNode::pivot,
                &PhShaderContrastNode::setPivot)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The brightness that stays, as seen on screen.");
  PhType<PhShaderChannelMixerNode>("ShaderChannelMixerNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(
          PhMeta::Description,
          "Makes each of the red, the green and the blue anew out of all "
          "three: a black and white as through a red filter, channels swapped.")
      .property("color", &PhShaderChannelMixerNode::color,
                &PhShaderChannelMixerNode::setColor)
      .property("red", &PhShaderChannelMixerNode::red,
                &PhShaderChannelMixerNode::setRed)
      .meta(PhMeta::Description,
            "How much of the red, the green and the blue goes into the red.")
      .property("green", &PhShaderChannelMixerNode::green,
                &PhShaderChannelMixerNode::setGreen)
      .meta(PhMeta::Description,
            "How much of the red, the green and the blue goes into the green.")
      .property("blue", &PhShaderChannelMixerNode::blue,
                &PhShaderChannelMixerNode::setBlue)
      .meta(PhMeta::Description,
            "How much of the red, the green and the blue goes into the blue.");
  PhType<PhShaderColorCurvesNode>("ShaderColorCurvesNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Bends red, green and blue each along a line of its own, "
                "through what five levels of it become. A grey bends all "
                "three alike; a tinted one tints only that part of the "
                "picture.")
      .property("color", &PhShaderColorCurvesNode::color,
                &PhShaderColorCurvesNode::setColor)
      .property("blacks", &PhShaderColorCurvesNode::blacks,
                &PhShaderColorCurvesNode::setBlacks)
      .meta(PhMeta::Description, "What 0 becomes.")
      .property("shadows", &PhShaderColorCurvesNode::shadows,
                &PhShaderColorCurvesNode::setShadows)
      .meta(PhMeta::Description, "What a quarter becomes.")
      .property("midtones", &PhShaderColorCurvesNode::midtones,
                &PhShaderColorCurvesNode::setMidtones)
      .meta(PhMeta::Description, "What a half becomes.")
      .property("lights", &PhShaderColorCurvesNode::lights,
                &PhShaderColorCurvesNode::setLights)
      .meta(PhMeta::Description, "What three quarters becomes.")
      .property("whites", &PhShaderColorCurvesNode::whites,
                &PhShaderColorCurvesNode::setWhites)
      .meta(PhMeta::Description, "What 1 becomes.");
  PhType<PhShaderLutNode>("ShaderLutNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Looks a colour up in a table (a .cube file) that each "
                "material or layer sets for itself; as it is in one that does "
                "not. The table is of colours as seen on screen, from 0 to 1: "
                "what is brighter is taken for 1.")
      .property("lut", &PhShaderLutNode::lut, &PhShaderLutNode::setLut)
      .meta(PhMeta::Description,
            "The name materials and layers set the table by. Nodes of the same "
            "name read the same table.")
      .property("description", &PhShaderLutNode::description,
                &PhShaderLutNode::setDescription)
      .property("color", &PhShaderLutNode::color, &PhShaderLutNode::setColor)
      .property("amount", &PhShaderLutNode::amount, &PhShaderLutNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far towards what the table says: 0 leaves the colour as it "
            "is.");
  PhType<PhShaderWhiteBalanceNode>("ShaderWhiteBalanceNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Takes the colour of the light a picture was taken in out of "
                "it, so that white is white.")
      .property("color", &PhShaderWhiteBalanceNode::color,
                &PhShaderWhiteBalanceNode::setColor)
      .property("temperature", &PhShaderWhiteBalanceNode::temperature,
                &PhShaderWhiteBalanceNode::setTemperature)
      .meta(PhMeta::Min, 1700.0)
      .meta(PhMeta::Max, 25000.0)
      .meta(PhMeta::Step, 50.0)
      .meta(PhMeta::Description,
            "The light it was taken in, in kelvin: a bulb is 2700, daylight "
            "6500, which leaves it as it is, a blue sky 10000. The higher, the "
            "warmer the picture gets.")
      .property("tint", &PhShaderWhiteBalanceNode::tint,
                &PhShaderWhiteBalanceNode::setTint)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How green that light was, as of some tubes: the higher, the more "
            "magenta the picture gets.");
  PhType<PhShaderColorTemperatureNode>("ShaderColorTemperatureNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "The colour of what glows at a temperature: a flame, molten "
                "metal, a lamp, a star.")
      .property("temperature", &PhShaderColorTemperatureNode::temperature,
                &PhShaderColorTemperatureNode::setTemperature)
      .meta(PhMeta::Min, 1700.0)
      .meta(PhMeta::Max, 25000.0)
      .meta(PhMeta::Step, 50.0)
      .meta(PhMeta::Description, "In kelvin: a candle is 1900, a bulb 2700, "
                                 "the sun 5800. As bright whatever it is.");
}
