#include "PhShaderLayerNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

PhShaderLayerOutputNode::PhShaderLayerOutputNode() {
  setName("Layer Output");
  addInput("color", "float3");
  addInput("opacity", "float");
}
void PhShaderLayerOutputNode::write(PhShaderWriter &out) const {
  out.line(std::format("return phGraphLayer({}, {});", out.input("color", 3),
                       out.input("opacity", 1)));
}

PhShaderPictureNode::PhShaderPictureNode() {
  setName("Picture");
  addInput("uv", "float2");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderPictureNode::write(PhShaderWriter &out) const {
  const std::string texel = out.local("texel");
  out.line(std::format(
      "float4 {} = {};", texel,
      out.picture(out.wired("uv") ? out.input("uv", 2) : std::string())));
  out.set("color", 3, texel + ".rgb");
  out.set("alpha", 1, texel + ".a");
}

PhShaderLayerInfoNode::PhShaderLayerInfoNode() {
  setName("Layer");
  addOutput("size", "float2");
  addOutput("aspect", "float");
}
void PhShaderLayerInfoNode::write(PhShaderWriter &out) const {
  out.set("size", 2, "phLayer.xy");
  out.set("aspect", 1, "phLayer.x / max(phLayer.y, 1e-6)");
}

PhShaderBlurNode::PhShaderBlurNode() {
  setName("Blur");
  addInput("uv", "float2");
  addInput("radius", "float");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderBlurNode::setSamples(int v) {
  change(_samples, std::clamp(v, 4, 128), "samples");
}
void PhShaderBlurNode::write(PhShaderWriter &out) const {
  out.usesPicture();
  const std::string texel = out.local("texel");
  out.line(std::format("float4 {} = phGraphBlur(phPicture, phPictureSampler, "
                       "{}, {}, {});",
                       texel, out.uv(), out.input("radius", 1), _samples));
  out.set("color", 3, texel + ".rgb");
  out.set("alpha", 1, texel + ".a");
}

PH_REGISTRATION {
  PhType<PhShaderLayerOutputNode>("ShaderLayerOutputNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderOutputNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Description,
                "What the graph comes to: what the layer shows, before its "
                "renderer's tint and its own opacity. An input with nothing "
                "wired in is the property of its name.")
      .property("color", &PhShaderLayerOutputNode::color,
                &PhShaderLayerOutputNode::setColor)
      .meta(PhMeta::Description,
            "As seen on screen, as every colour in the graph.")
      .property("opacity", &PhShaderLayerOutputNode::opacity,
                &PhShaderLayerOutputNode::setOpacity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Wire the picture's alpha in for what is see-through in it to "
            "stay so.");
  PhType<PhShaderPictureNode>("ShaderPictureNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "What the layer shows without the graph: its image, movie, "
                "camera or canvas. Read where the pixel is when no UV is wired "
                "in. Nothing, and see-through, on a layer without one.");
  PhType<PhShaderLayerInfoNode>("ShaderLayerInfoNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The layer that is drawn: its size, and how many times as wide "
                "as high it is.");
  PhType<PhShaderBlurNode>("ShaderBlurNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The layer's picture (as Picture has it), blurred.")
      .property("radius", &PhShaderBlurNode::radius,
                &PhShaderBlurNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far it reaches, in the layer's own size. Wire a mask in to "
            "blur a part of the picture.")
      .property("samples", &PhShaderBlurNode::samples,
                &PhShaderBlurNode::setSamples)
      .meta(PhMeta::Min, 4.0)
      .meta(PhMeta::Max, 128.0)
      .meta(PhMeta::Description,
            "Places read for each pixel; each costs. Too few for the radius "
            "show as rings: 32 do up to about 10 px, 128 up to about 25.");
}
