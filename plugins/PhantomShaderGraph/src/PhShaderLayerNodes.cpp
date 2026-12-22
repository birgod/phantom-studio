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
  addOutput("picture", kPhShaderPicture);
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

PhShaderPassNode::PhShaderPassNode() {
  setName("Pass");
  addInput("color", "float3");
  addInput("alpha", "float");
  addOutput("picture", kPhShaderPicture);
}
int PhShaderPassNode::drawPicture(PhShaderWriter &out) const {
  const bool data = _content == Content::Data;
  return out.draw(
      {.divisor = static_cast<int>(_resolution), .data = data}, [&] {
        const std::string value = std::format(
            "float4({}, {})", out.input("color", 3), out.input("alpha", 1));
        out.line(data ? std::format("return {};", value)
                      : std::format("return phGraphStore({});", value));
      });
}

PhShaderSampleNode::PhShaderSampleNode() {
  setName("Sample");
  addInput("picture", kPhShaderPicture);
  addInput("uv", "float2");
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderSampleNode::write(PhShaderWriter &out) const {
  const std::string texel = out.local("texel");
  out.line(
      std::format("float4 {} = {};", texel,
                  out.sample("picture", out.wired("uv") ? out.input("uv", 2)
                                                        : std::string())));
  out.set("color", 3, texel + ".rgb");
  out.set("alpha", 1, texel + ".a");
}

PhShaderGaussianBlurNode::PhShaderGaussianBlurNode() {
  setName("Gaussian Blur");
  addInput("picture", kPhShaderPicture);
  addInput("radius", "float");
  addOutput("picture", kPhShaderPicture);
}
int PhShaderGaussianBlurNode::drawPicture(PhShaderWriter &out) const {
  const int picture = out.passOf("picture", /*mipmaps=*/true);
  const PhShaderWriter::Target target{.divisor = static_cast<int>(_resolution),
                                      .data = holdsData(out)};
  const auto along = [&](int from, const char *way) {
    return out.draw(target, [&] {
      out.line(std::format("return phGraphGaussian({}, at.uv, {}, {});",
                           out.readPass(from), out.input("radius", 1), way));
    });
  };
  return along(along(picture, "float2(1.0, 0.0)"), "float2(0.0, 1.0)");
}
bool PhShaderGaussianBlurNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

PhShaderFeedbackNode::PhShaderFeedbackNode() {
  setName("Feedback");
  addInput("picture", kPhShaderPicture);
  addOutput("picture", kPhShaderPicture);
}
int PhShaderFeedbackNode::drawPicture(PhShaderWriter &out) const {
  out.usesTime();
  return out.previous("picture");
}
bool PhShaderFeedbackNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

PhShaderFrameTimeNode::PhShaderFrameTimeNode() {
  setName("Frame Time");
  addInput("halfLife", "float");
  addOutput("seconds", "float");
  addOutput("keep", "float");
}
void PhShaderFrameTimeNode::write(PhShaderWriter &out) const {
  out.usesTime();
  out.set("seconds", 1, "phGraphFrameTime()");
  out.set("keep", 1,
          std::format("exp2(-phGraphFrameTime() / max({}, 1e-6))",
                      out.input("halfLife", 1)));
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
  PhType<PhShaderPassNode>("ShaderPassNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Draws what is wired into it as a picture of its own, before "
                "the layer: for a blur to work on, or for Sample to read "
                "elsewhere than at the pixel.")
      .beginEnum<PhShaderResolution>("ShaderResolution")
      .value("Full", PhShaderResolution::Full)
      .value("Half", PhShaderResolution::Half)
      .value("Quarter", PhShaderResolution::Quarter)
      .value("Eighth", PhShaderResolution::Eighth)
      .endEnum()
      .beginEnum<PhShaderPassNode::Content>("ShaderPassContent")
      .value("Color", PhShaderPassNode::Content::Color)
      .value("Data", PhShaderPassNode::Content::Data)
      .endEnum()
      .property("color", &PhShaderPassNode::color, &PhShaderPassNode::setColor)
      .property("alpha", &PhShaderPassNode::alpha, &PhShaderPassNode::setAlpha)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("resolution", &PhShaderPassNode::resolution,
                &PhShaderPassNode::setResolution)
      .meta(PhMeta::Description,
            "For the layer's own size. Half has a quarter of the pixels, and "
            "of the cost.")
      .property("content", &PhShaderPassNode::content,
                &PhShaderPassNode::setContent)
      .meta(PhMeta::Description,
            "Color is a picture: what is see-through has no colour to give to "
            "a blur. Data is four numbers as they are, below 0 and above 1 "
            "too, in 32 bits each: a position, a height, a speed.");
  PhType<PhShaderSampleNode>("ShaderSampleNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Reads a picture where the pixel is, or at the UV wired in. "
                "The layer's own when no picture is.");
  PhType<PhShaderGaussianBlurNode>("ShaderGaussianBlurNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(
          PhMeta::Description,
          "Blurs a picture, the layer's own when none is wired in, by "
          "any radius for about the same cost. Its result is a picture, for "
          "Sample to read.")
      .property("radius", &PhShaderGaussianBlurNode::radius,
                &PhShaderGaussianBlurNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How far it reaches, in the layer's own size.")
      .property("resolution", &PhShaderGaussianBlurNode::resolution,
                &PhShaderGaussianBlurNode::setResolution)
      .meta(PhMeta::Description,
            "What it is drawn at, for the layer's own size. A wide blur has "
            "nothing in it that Half or Quarter would lose.");
  PhType<PhShaderFeedbackNode>("ShaderFeedbackNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "The picture wired in as it was a frame earlier, for trails "
                "and what grows out of itself: wire a Pass in, read this with "
                "Sample, and have that Pass draw what comes of it. Nothing, "
                "and see-through, in the "
                "first frame. What reads it is redrawn all the time.");
  PhType<PhShaderFrameTimeNode>("ShaderFrameTimeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "How long ago the frame before was: multiply a speed by the "
                "seconds, and what a Feedback gives by keep, for them to be "
                "the same at any frame rate. 0 in the first frame, and a tenth "
                "of a second at most.")
      .property("halfLife", &PhShaderFrameTimeNode::halfLife,
                &PhShaderFrameTimeNode::setHalfLife)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Keep is what is left after the frame of something that halves in "
            "this time.");
}
