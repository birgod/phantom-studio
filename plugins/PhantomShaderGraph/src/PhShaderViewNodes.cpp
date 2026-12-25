#include "PhShaderViewNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderScreenPositionNode::PhShaderScreenPositionNode() {
  setName("Screen Position");
  addOutput("uv", "float2");
  addOutput("square", "float2");
  addOutput("pixel", "float2");
  addOutput("size", "float2");
  addOutput("depth", "float");
}
void PhShaderScreenPositionNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the picture");
  out.usesView();
  out.set("uv", 2, "phGraphScreen(at)");
  out.set("square", 2, "(at.pixel - phView[1].xy) / phView[1].w");
  out.set("pixel", 2, "at.pixel - phView[1].xy");
  out.set("size", 2, "phView[1].zw");
  out.set("depth", 1, "phGraphAhead(at.drawn)");
}

PhShaderSceneDepthNode::PhShaderSceneDepthNode() {
  setName("Scene Depth");
  addInput("uv", "float2");
  addOutput("depth", "float");
  addOutput("gap", "float");
  addOutput("position", "float3");
  addOutput("hit", "float");
}
void PhShaderSceneDepthNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the picture");
  out.usesDepth();
  const std::string uv = out.local("uv");
  out.line(
      std::format("const float2 {} = {};", uv,
                  out.wired("uv") ? out.input("uv", 2) : "phGraphScreen(at)"));
  const std::string behind = out.local("behind");
  out.line(std::format("const float {} = phGraphBehind({});", behind, uv));
  out.set("depth", 1, behind);
  out.set("gap", 1, std::format("{} - phGraphAhead(at.drawn)", behind));
  out.set("position", 3, std::format("phGraphSeen({}, {})", uv, behind));
  out.set("hit", 1, std::format("{} < kPhGraphFar ? 1.0 : 0.0", behind));
}

PhShaderSceneColorNode::PhShaderSceneColorNode() {
  setName("Scene Color");
  addInput("uv", "float2");
  addInput("blur", "float");
  addOutput("color", "float3");
}
void PhShaderSceneColorNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the picture");
  out.usesColor();
  out.set(
      "color", 3,
      std::format("phGraphSceneColor(at, {}, max({}, 0.0))",
                  out.wired("uv") ? out.input("uv", 2) : "phGraphScreen(at)",
                  out.input("blur", 1)));
}

PhShaderRefractionNode::PhShaderRefractionNode() {
  setName("Refraction");
  addInput("normal", "float3");
  addInput("ior", "float");
  addInput("thickness", "float");
  addInput("roughness", "float");
  addOutput("color", "float3");
  addOutput("uv", "float2");
}
void PhShaderRefractionNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the picture");
  out.usesDepth();
  out.usesColor();
  out.set("uv", 2,
          std::format("phGraphRefracted(at, {}, {}, {})",
                      out.wired("normal")
                          ? std::format("phGraphNormalize({}, at.normal)",
                                        out.input("normal", 3))
                          : "at.normal",
                      out.input("ior", 1), out.input("thickness", 1)));
  const std::string roughness = out.local("roughness");
  out.line(std::format("const float {} = saturate({});", roughness,
                       out.input("roughness", 1)));
  // As the reflections have it, twice as rough is four times as wide.
  out.set("color", 3,
          std::format("phGraphSceneColor(at, {0}, {1} * {1} * 0.12)",
                      out.local("out_uv"), roughness));
}

PhShaderDepthFadeNode::PhShaderDepthFadeNode() {
  setName("Depth Fade");
  addInput("distance", "float");
  addOutput("fade", "float");
  addOutput("contact", "float");
}
void PhShaderDepthFadeNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the picture");
  out.usesDepth();
  const std::string fade = out.local("fade");
  out.line(std::format("const float {} = saturate((phGraphBehind("
                       "phGraphScreen(at)) - phGraphAhead(at.drawn)) / "
                       "max({}, 1e-5));",
                       fade, out.input("distance", 1)));
  out.set("fade", 1, fade);
  out.set("contact", 1, std::format("1.0 - {}", fade));
}

PH_REGISTRATION {
  PhType<PhShaderScreenPositionNode>("ShaderScreenPositionNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "Where in the picture the pixel is, whatever it is on: a "
                "pattern made of it stands still as the surface moves. uv is 0 "
                "to 1 from the top left; square is that in heights of the "
                "picture, which nothing is stretched by; pixel and size are in "
                "pixels. depth is how far the surface is, in metres along the "
                "way the view looks.");
  PhType<PhShaderSceneDepthNode>("ShaderSceneDepthNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The opaque thing seen behind the pixel, or at the uv of a "
                "Screen Position: how far it is, in metres along the way the "
                "view looks, how much further than the surface (gap), and "
                "where in the world. hit is 0 where there is none, which is a "
                "million metres away. Only a material that is transparent or "
                "additive has anything behind it.");
  PhType<PhShaderSceneColorNode>("ShaderSceneColorNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "What the opaque things behind the pixel look like, or at the "
                "uv of a Screen Position: frosted glass, a heat haze, a lens "
                "that turns colours round. Into the emission of a surface "
                "whose base colour is black and whose opacity is 1. Black in a "
                "material that is neither transparent nor additive, and "
                "without the other transparent things.")
      .property("blur", &PhShaderSceneColorNode::blur,
                &PhShaderSceneColorNode::setBlur)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.2)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "How far it is blurred, in heights of the picture. Reads it 24 "
            "times, 0 once.");
  PhType<PhShaderRefractionNode>("ShaderRefractionNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "What is behind the surface, seen through it as through glass "
                "or water: bent by the way it faces, or a normal wired in. "
                "Into the emission, as a Scene Color, which can also read at "
                "its uv. Only what is in the picture can be seen through it.")
      .property("ior", &PhShaderRefractionNode::ior,
                &PhShaderRefractionNode::setIor)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3.0)
      .meta(PhMeta::Description,
            "The index of refraction: 1 bends nothing, water is 1.33, glass "
            "1.5.")
      .property("thickness", &PhShaderRefractionNode::thickness,
                &PhShaderRefractionNode::setThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far the light goes on inside, in metres: the further, the "
            "more what is behind is moved.")
      .property("roughness", &PhShaderRefractionNode::roughness,
                &PhShaderRefractionNode::setRoughness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Frosted glass: blurs it. Reads the picture 24 times, 0 once.");
  PhType<PhShaderDepthFadeNode>("ShaderDepthFadeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "Goes from 0 where the surface meets the opaque thing behind "
                "it to 1 (fade), and the other way round (contact). Into the "
                "opacity fade hides the hard edge of smoke or water; into the "
                "emission contact is the glow of a force field. Only for a "
                "material that is transparent or additive: any other has fade "
                "1.")
      .property("distance", &PhShaderDepthFadeNode::distance,
                &PhShaderDepthFadeNode::setDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far behind the surface that is, in metres along the way the "
            "view looks.");
}
