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
