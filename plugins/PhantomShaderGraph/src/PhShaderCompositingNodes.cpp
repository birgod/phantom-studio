#include "PhShaderCompositingNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

namespace {

// phGraphBlend's functions, by the mode.
const char *nameOf(PhShaderBlendNode::Mode mode) {
  using Mode = PhShaderBlendNode::Mode;
  switch (mode) {
  case Mode::Normal:
    return "phGraphNormal";
  case Mode::Add:
    return "phGraphAdd";
  case Mode::Subtract:
    return "phGraphSubtract";
  case Mode::Multiply:
    return "phGraphMultiply";
  case Mode::Screen:
    return "phGraphScreen";
  case Mode::Overlay:
    return "phGraphOverlay";
  case Mode::SoftLight:
    return "phGraphSoftLight";
  case Mode::HardLight:
    return "phGraphHardLight";
  case Mode::ColorDodge:
    return "phGraphColorDodge";
  case Mode::ColorBurn:
    return "phGraphColorBurn";
  case Mode::Darken:
    return "phGraphDarken";
  case Mode::Lighten:
    return "phGraphLighten";
  case Mode::Difference:
    return "phGraphDifference";
  case Mode::Exclusion:
    return "phGraphExclusion";
  }
  return "phGraphNormal";
}

} // namespace

PhShaderBlendNode::PhShaderBlendNode() {
  setName("Blend");
  addInput("base", "float3");
  addInput("baseAlpha", "float");
  addInput("top", "float3");
  addInput("topAlpha", "float");
  addInput("amount", "float");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderBlendNode::write(PhShaderWriter &out) const {
  const std::string base = out.local("base");
  const std::string top = out.local("top");
  const std::string blended = out.local("blended");
  out.line(std::format("float4 {} = float4({}, {});", base,
                       out.input("base", 3), out.input("baseAlpha", 1)));
  out.line(std::format("float4 {} = float4({}, saturate({}) * saturate({}));",
                       top, out.input("top", 3), out.input("topAlpha", 1),
                       out.input("amount", 1)));
  out.line(std::format("float4 {0} = phGraphOver({1}, {2}, {3}({1}.rgb, "
                       "{2}.rgb));",
                       blended, base, top, nameOf(_mode)));
  out.set("color", 3, blended + ".rgb");
  out.set("alpha", 1, blended + ".a");
}

PhShaderChromaKeyNode::PhShaderChromaKeyNode() {
  setName("Chroma Key");
  addInput("color", "float3");
  addInput("alpha", "float");
  addInput("key", "float3");
  addInput("tolerance", "float");
  addInput("softness", "float");
  addInput("spill", "float");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderChromaKeyNode::write(PhShaderWriter &out) const {
  const std::string keyed = out.local("keyed");
  out.line(std::format("float4 {} = phGraphChromaKey({}, {}, {}, {}, {});",
                       keyed, out.input("color", 3), out.input("key", 3),
                       out.input("tolerance", 1), out.input("softness", 1),
                       out.input("spill", 1)));
  out.set("color", 3, keyed + ".rgb");
  out.set("alpha", 1, std::format("{}.a * {}", keyed, out.input("alpha", 1)));
}

PhShaderLumaKeyNode::PhShaderLumaKeyNode() {
  setName("Luma Key");
  addInput("color", "float3");
  addInput("alpha", "float");
  addInput("threshold", "float");
  addInput("softness", "float");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderLumaKeyNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("color");
  const std::string kept = out.local("kept");
  out.line(std::format("float3 {} = {};", color, out.input("color", 3)));
  out.line(std::format("float {} = phGraphLumaKey({}, {}, {});", kept, color,
                       out.input("threshold", 1), out.input("softness", 1)));
  out.set("color", 3, color);
  out.set("alpha", 1,
          std::format("{} * {}", _invert ? "(1.0 - " + kept + ")" : kept,
                      out.input("alpha", 1)));
}

PhShaderDisplaceNode::PhShaderDisplaceNode() {
  setName("Displace");
  addInput("uv", "float2");
  addInput("map", "float2");
  addInput("amount", "float");
  addOutput("uv", "float2");
}
void PhShaderDisplaceNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphDisplace({}, {} - {}, {})", out.uv(),
                      out.input("map", 2), phShaderLiteral({_middle}, 1),
                      out.input("amount", 1)));
}

PhShaderEdgeNode::PhShaderEdgeNode() {
  setName("Edge");
  addInput("picture", kPhShaderPicture);
  addInput("uv", "float2");
  addInput("reach", "float");
  addInput("strength", "float");
  addOutput("edge", "float");
}
void PhShaderEdgeNode::write(PhShaderWriter &out) const {
  const std::string picture = out.local("picture");
  out.line(std::format("Picture {};", picture));
  out.givePicture("picture", picture, /*mipmaps=*/false);
  out.set("edge", 1,
          std::format("saturate(phGraphEdge({}, {}, {}) * {})", picture,
                      out.uv(), out.input("reach", 1),
                      out.input("strength", 1)));
}

PH_REGISTRATION {
  PhType<PhShaderBlendNode>("ShaderBlendNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Puts one colour over another, the way image editors do, each "
                "with its alpha.")
      .beginEnum<PhShaderBlendNode::Mode>("ShaderBlendMode")
      .value("Normal", PhShaderBlendNode::Mode::Normal)
      .value("Add", PhShaderBlendNode::Mode::Add)
      .value("Subtract", PhShaderBlendNode::Mode::Subtract)
      .value("Multiply", PhShaderBlendNode::Mode::Multiply)
      .value("Screen", PhShaderBlendNode::Mode::Screen)
      .value("Overlay", PhShaderBlendNode::Mode::Overlay)
      .value("SoftLight", PhShaderBlendNode::Mode::SoftLight)
      .value("HardLight", PhShaderBlendNode::Mode::HardLight)
      .value("ColorDodge", PhShaderBlendNode::Mode::ColorDodge)
      .value("ColorBurn", PhShaderBlendNode::Mode::ColorBurn)
      .value("Darken", PhShaderBlendNode::Mode::Darken)
      .value("Lighten", PhShaderBlendNode::Mode::Lighten)
      .value("Difference", PhShaderBlendNode::Mode::Difference)
      .value("Exclusion", PhShaderBlendNode::Mode::Exclusion)
      .endEnum()
      .property("mode", &PhShaderBlendNode::mode, &PhShaderBlendNode::setMode)
      .property("base", &PhShaderBlendNode::base, &PhShaderBlendNode::setBase)
      .meta(PhMeta::Description, "What is below.")
      .property("baseAlpha", &PhShaderBlendNode::baseAlpha,
                &PhShaderBlendNode::setBaseAlpha)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("top", &PhShaderBlendNode::top, &PhShaderBlendNode::setTop)
      .meta(PhMeta::Description, "What goes over it.")
      .property("topAlpha", &PhShaderBlendNode::topAlpha,
                &PhShaderBlendNode::setTopAlpha)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("amount", &PhShaderBlendNode::amount,
                &PhShaderBlendNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the top there is: 0 is the base.");
  PhType<PhShaderChromaKeyNode>("ShaderChromaKeyNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Takes one colour out, as from a green screen: wire a "
                "picture's colour and alpha in, and what comes out into the "
                "output. Shadows and folds of the screen go with it, being of "
                "the same colour.")
      .property("color", &PhShaderChromaKeyNode::color,
                &PhShaderChromaKeyNode::setColor)
      .property("alpha", &PhShaderChromaKeyNode::alpha,
                &PhShaderChromaKeyNode::setAlpha)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("key", &PhShaderChromaKeyNode::key,
                &PhShaderChromaKeyNode::setKey)
      .meta(PhMeta::Description,
            "What is taken out, picked off the screen in the picture. A grey "
            "takes out nothing: that is for a Luma Key.")
      .property("tolerance", &PhShaderChromaKeyNode::tolerance,
                &PhShaderChromaKeyNode::setTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much paler or darker than the key still goes altogether. "
            "Raise it until the screen is gone.")
      .property("softness", &PhShaderChromaKeyNode::softness,
                &PhShaderChromaKeyNode::setSoftness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How gradually it stops going from there: hair, smoke, glass.")
      .property("spill", &PhShaderChromaKeyNode::spill,
                &PhShaderChromaKeyNode::setSpill)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the screen's light is taken off what stays, which is "
            "greyer for it where it had that colour.");
  PhType<PhShaderLumaKeyNode>("ShaderLumaKeyNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Color")
      .typeMeta(PhMeta::Description,
                "Takes out what is dark, or inverted what is bright: fire, "
                "smoke or lettering filmed on black.")
      .property("color", &PhShaderLumaKeyNode::color,
                &PhShaderLumaKeyNode::setColor)
      .property("alpha", &PhShaderLumaKeyNode::alpha,
                &PhShaderLumaKeyNode::setAlpha)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("threshold", &PhShaderLumaKeyNode::threshold,
                &PhShaderLumaKeyNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The brightness, as seen on screen, that is half gone.")
      .property("softness", &PhShaderLumaKeyNode::softness,
                &PhShaderLumaKeyNode::setSoftness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "From all gone to all there, around the threshold.")
      .property("invert", &PhShaderLumaKeyNode::invert,
                &PhShaderLumaKeyNode::setInvert);
  PhType<PhShaderDisplaceNode>("ShaderDisplaceNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Pushes a picture about by another: wire a noise, a texture or "
                "a picture's colour into the map, and the UV into the Picture "
                "or Sample that is to bend.")
      .property("map", &PhShaderDisplaceNode::map,
                &PhShaderDisplaceNode::setMap)
      .meta(PhMeta::Description,
            "The first number, a colour's red, moves to the right and the "
            "second, its green, up; less than the middle the other way.")
      .property("amount", &PhShaderDisplaceNode::amount,
                &PhShaderDisplaceNode::setAmount)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How far a map of 1 more than the middle moves it, in the layer's "
            "own size.")
      .property("middle", &PhShaderDisplaceNode::middle,
                &PhShaderDisplaceNode::setMiddle)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The map that moves nothing: 0.5 for a picture or a noise, 0 for "
            "numbers of both signs.");
  PhType<PhShaderEdgeNode>("ShaderEdgeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Finds the edges in a picture, the layer's own when none is "
                "wired in: 1 between black and white, or between something "
                "bright and nothing, and 0 where all is alike.")
      .property("reach", &PhShaderEdgeNode::reach, &PhShaderEdgeNode::setReach)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far around it looks, in the layer's own size: how thick the "
            "lines are.")
      .property("strength", &PhShaderEdgeNode::strength,
                &PhShaderEdgeNode::setStrength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "Times what it finds, for faint ones.");
}
