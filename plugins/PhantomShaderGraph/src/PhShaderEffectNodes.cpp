#include "PhShaderEffectNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

PhShaderEffectNode::PhShaderEffectNode(
    const char *name,
    std::initializer_list<std::pair<const char *, const char *>> inputs) {
  setName(name);
  addInput("picture", kPhShaderPicture);
  addInput("uv", "float2");
  for (const auto &[input, type] : inputs)
    addInput(input, type);
  addOutput("color", "float3");
  addOutput("alpha", "float");
}
void PhShaderEffectNode::write(PhShaderWriter &out) const {
  const std::string picture = out.local("picture");
  out.line(std::format("Picture {};", picture));
  out.givePicture("picture", picture, /*mipmaps=*/false);
  const std::string texel = out.local("texel");
  out.line(
      std::format("float4 {} = {};", texel, effect(out, picture, out.uv())));
  out.set("color", 3, texel + ".rgb");
  out.set("alpha", 1, texel + ".a");
}

PhShaderSharpenNode::PhShaderSharpenNode()
    : PhShaderEffectNode("Sharpen",
                         {{"radius", "float"}, {"amount", "float"}}) {}
std::string PhShaderSharpenNode::effect(PhShaderWriter &out,
                                        const std::string &picture,
                                        const std::string &uv) const {
  return std::format("phGraphSharpen({}, {}, {}, {})", picture, uv,
                     out.input("radius", 1), out.input("amount", 1));
}

PhShaderBilateralNode::PhShaderBilateralNode()
    : PhShaderEffectNode("Bilateral",
                         {{"radius", "float"}, {"tolerance", "float"}}) {}
void PhShaderBilateralNode::setSamples(int v) {
  change(_samples, std::clamp(v, 4, 128), "samples");
}
std::string PhShaderBilateralNode::effect(PhShaderWriter &out,
                                          const std::string &picture,
                                          const std::string &uv) const {
  return std::format("phGraphBilateral({}, {}, {}, {}, {})", picture, uv,
                     out.input("radius", 1), out.input("tolerance", 1),
                     _samples);
}

PhShaderKuwaharaNode::PhShaderKuwaharaNode()
    : PhShaderEffectNode("Kuwahara", {{"radius", "float"}}) {}
std::string PhShaderKuwaharaNode::effect(PhShaderWriter &out,
                                         const std::string &picture,
                                         const std::string &uv) const {
  return std::format("phGraphKuwahara({}, {}, {})", picture, uv,
                     out.input("radius", 1));
}

PhShaderRgbShiftNode::PhShaderRgbShiftNode()
    : PhShaderEffectNode("RGB Shift", {{"shift", "float2"}}) {}
std::string PhShaderRgbShiftNode::effect(PhShaderWriter &out,
                                         const std::string &picture,
                                         const std::string &uv) const {
  return std::format("phGraphShiftColors({}, {}, {})", picture, uv,
                     out.input("shift", 2));
}

PhShaderHalftoneNode::PhShaderHalftoneNode()
    : PhShaderEffectNode("Halftone",
                         {{"dotSize", "float"}, {"angle", "float"}}) {}
std::string PhShaderHalftoneNode::effect(PhShaderWriter &out,
                                         const std::string &picture,
                                         const std::string &uv) const {
  return std::format("phGraphHalftone({}, {}, {}, {}, {})", picture, uv,
                     out.input("dotSize", 1), out.input("angle", 1),
                     _colored ? "true" : "false");
}

PhShaderVhsNode::PhShaderVhsNode()
    : PhShaderEffectNode("VHS", {{"amount", "float"}}) {}
std::string PhShaderVhsNode::effect(PhShaderWriter &out,
                                    const std::string &picture,
                                    const std::string &uv) const {
  out.usesTime();
  return std::format("phGraphVhs({}, {}, {}, phGraphTime())", picture, uv,
                     out.input("amount", 1));
}

PhShaderTrailNode::PhShaderTrailNode() {
  setName("Trail");
  addInput("picture", kPhShaderPicture);
  addInput("halfLife", "float");
  addOutput("picture", kPhShaderPicture);
}
int PhShaderTrailNode::drawPicture(PhShaderWriter &out) const {
  out.usesTime();
  const int now = out.passOf("picture", /*mipmaps=*/false);
  const int before = out.previousOwn();
  return out.draw({.data = holdsData(out)}, [&] {
    out.line(std::format("float4 now = phGraphSample({}, at.uv);",
                         out.readPass(now)));
    out.line(std::format("float4 before = phGraphSample({}, at.uv);",
                         out.readPass(before)));
    // In the first frame there is nothing before it.
    out.line(std::format("float keep = phGraphFrameTime() > 0.0 ? "
                         "exp2(-phGraphFrameTime() / max({}, 1e-6)) : 0.0;",
                         out.input("halfLife", 1)));
    out.line(_mode == Mode::Trail ? "return max(now, before * keep);"
                                  : "return lerp(now, before, keep);");
  });
}
bool PhShaderTrailNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

PH_REGISTRATION {
  PhType<PhShaderSharpenNode>("ShaderSharpenNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Makes what differs from its surroundings differ more: finer "
                "detail, crisper edges.")
      .property("radius", &PhShaderSharpenNode::radius,
                &PhShaderSharpenNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How far around it looks, in the layer's own size: 1 for the "
            "finest detail, more for a stronger local contrast.")
      .property("amount", &PhShaderSharpenNode::amount,
                &PhShaderSharpenNode::setAmount)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How much more. Below 0 it is softer.");
  PhType<PhShaderBilateralNode>("ShaderBilateralNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description, "A blur that stops at edges: skin and "
                                     "noise get smooth, and outlines stay.")
      .property("radius", &PhShaderBilateralNode::radius,
                &PhShaderBilateralNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How far it reaches, in the layer's own size.")
      .property("tolerance", &PhShaderBilateralNode::tolerance,
                &PhShaderBilateralNode::setTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How unlike a colour may be and still be mixed in: small keeps "
            "faint edges, large is an ordinary blur.")
      .property("samples", &PhShaderBilateralNode::samples,
                &PhShaderBilateralNode::setSamples)
      .meta(PhMeta::Min, 4.0)
      .meta(PhMeta::Max, 128.0)
      .meta(PhMeta::Description, "Places read for each pixel; each costs. Too "
                                 "few for the radius show as grain.");
  PhType<PhShaderKuwaharaNode>("ShaderKuwaharaNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Paints the picture in dabs of a brush, which end where things "
                "do. Reads it 100 times a pixel.")
      .property("radius", &PhShaderKuwaharaNode::radius,
                &PhShaderKuwaharaNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How large the dabs are, in the layer's own size.");
  PhType<PhShaderRgbShiftNode>("ShaderRgbShiftNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description, "Red to one side and blue to the other, "
                                     "as a poor lens or a bad cable has them.")
      .property("shift", &PhShaderRgbShiftNode::shift,
                &PhShaderRgbShiftNode::setShift)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How far red goes, to the right and up, in the layer's own size; "
            "blue goes as far the other way.");
  PhType<PhShaderHalftoneNode>("ShaderHalftoneNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Prints the picture: rows of dots, larger where it is darker.")
      .property("dotSize", &PhShaderHalftoneNode::size,
                &PhShaderHalftoneNode::setSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "How far apart the dots are, in the layer's own size.")
      .property("angle", &PhShaderHalftoneNode::angle,
                &PhShaderHalftoneNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How the rows are turned, counterclockwise.")
      .property("colored", &PhShaderHalftoneNode::colored,
                &PhShaderHalftoneNode::setColored)
      .meta(PhMeta::Description, "Cyan, magenta and yellow dots, each in rows "
                                 "of its own, or black ones alone.");
  PhType<PhShaderVhsNode>("ShaderVhsNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "An old video tape: lines slip, colours run, and there is "
                "noise in it, with a band of it that wanders up.")
      .property("amount", &PhShaderVhsNode::amount, &PhShaderVhsNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 4.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How worn it is: 0 is the picture as it was.");
  PhType<PhShaderTrailNode>("ShaderTrailNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A picture that takes its time to go: what moves in it leaves "
                "a trail, or comes and goes softly. Its result is a picture, "
                "for Sample to read. What reads it is redrawn all the time.")
      .beginEnum<PhShaderTrailNode::Mode>("ShaderTrailMode")
      .value("Trail", PhShaderTrailNode::Mode::Trail)
      .value("Smooth", PhShaderTrailNode::Mode::Smooth)
      .endEnum()
      .property("mode", &PhShaderTrailNode::mode, &PhShaderTrailNode::setMode)
      .meta(PhMeta::Description,
            "Trail keeps what is brighter and lets it fade; Smooth has "
            "everything on its way to what it is now, dark or bright.")
      .property("halfLife", &PhShaderTrailNode::halfLife,
                &PhShaderTrailNode::setHalfLife)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "In this time half of it is gone, at any frame rate.");
}
