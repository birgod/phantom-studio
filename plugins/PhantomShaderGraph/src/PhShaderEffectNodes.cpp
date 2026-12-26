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
  out.givePicture("picture", picture, readsSmaller());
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

PhShaderGrowNode::PhShaderGrowNode()
    : PhShaderEffectNode("Grow", {{"radius", "float"}}) {}
std::string PhShaderGrowNode::effect(PhShaderWriter &out,
                                     const std::string &picture,
                                     const std::string &uv) const {
  return std::format("phGraphGrow({}, {}, {})", picture, uv,
                     out.input("radius", 1));
}

PhShaderMedianNode::PhShaderMedianNode()
    : PhShaderEffectNode("Median", {{"radius", "float"}}) {}
std::string PhShaderMedianNode::effect(PhShaderWriter &out,
                                       const std::string &picture,
                                       const std::string &uv) const {
  return std::format("phGraphMedian({}, {}, {})", picture, uv,
                     out.input("radius", 1));
}

PhShaderStreaksNode::PhShaderStreaksNode()
    : PhShaderEffectNode("Streaks", {{"threshold", "float"},
                                     {"length", "float"},
                                     {"lines", "float"},
                                     {"angle", "float"},
                                     {"strength", "float"}}) {}
std::string PhShaderStreaksNode::effect(PhShaderWriter &out,
                                        const std::string &picture,
                                        const std::string &uv) const {
  return std::format("phGraphStreaks({}, {}, {}, {}, {}, {}, {})", picture, uv,
                     out.input("threshold", 1), out.input("length", 1),
                     out.input("lines", 1), out.input("angle", 1),
                     out.input("strength", 1));
}

PhShaderLensFlareNode::PhShaderLensFlareNode()
    : PhShaderEffectNode("Lens Flare", {{"threshold", "float"},
                                        {"ghosts", "float"},
                                        {"spread", "float"},
                                        {"halo", "float"},
                                        {"fringe", "float"},
                                        {"strength", "float"}}) {}
std::string PhShaderLensFlareNode::effect(PhShaderWriter &out,
                                          const std::string &picture,
                                          const std::string &uv) const {
  return std::format(
      "phGraphLensFlare({}, {}, {}, {}, {}, {}, {}, {})", picture, uv,
      out.input("threshold", 1), out.input("ghosts", 1), out.input("spread", 1),
      out.input("halo", 1), out.input("fringe", 1), out.input("strength", 1));
}

PhShaderBlockGlitchNode::PhShaderBlockGlitchNode()
    : PhShaderEffectNode(
          "Block Glitch",
          {{"amount", "float"}, {"blockSize", "float"}, {"rate", "float"}}) {}
std::string PhShaderBlockGlitchNode::effect(PhShaderWriter &out,
                                            const std::string &picture,
                                            const std::string &uv) const {
  out.usesTime();
  return std::format("phGraphBlockGlitch({}, {}, {}, {}, {}, phGraphTime())",
                     picture, uv, out.input("amount", 1),
                     out.input("blockSize", 1), out.input("rate", 1));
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

PhShaderCrtNode::PhShaderCrtNode()
    : PhShaderEffectNode(
          "CRT",
          {{"lines", "float"}, {"curve", "float"}, {"amount", "float"}}) {}
std::string PhShaderCrtNode::effect(PhShaderWriter &out,
                                    const std::string &picture,
                                    const std::string &uv) const {
  return std::format("phGraphCrt({}, {}, {}, {}, {})", picture, uv,
                     out.input("lines", 1), out.input("curve", 1),
                     out.input("amount", 1));
}

PhShaderPixelSortNode::PhShaderPixelSortNode()
    : PhShaderEffectNode("Pixel Sort",
                         {{"threshold", "float"}, {"length", "float"}}) {}
std::string PhShaderPixelSortNode::effect(PhShaderWriter &out,
                                          const std::string &picture,
                                          const std::string &uv) const {
  return std::format("phGraphPixelSort({}, {}, {}, {}, {}, {})", picture, uv,
                     out.input("threshold", 1), out.input("length", 1),
                     _vertical ? "true" : "false",
                     _reversed ? "true" : "false");
}

PhShaderFlowNode::PhShaderFlowNode()
    : PhShaderEffectNode(
          "Flow",
          {{"reach", "float"}, {"strokeSize", "float"}, {"speed", "float"}}) {}
std::string PhShaderFlowNode::effect(PhShaderWriter &out,
                                     const std::string &picture,
                                     const std::string &uv) const {
  const bool contours = _follow == Follow::Contours;
  std::string moment = "0.0";
  // Of a still one nothing is to be drawn anew.
  if (!contours && (_speed != 0.0f || out.wired("speed"))) {
    out.usesTime();
    moment = std::format("phGraphTime() * {}", out.input("speed", 1));
  }
  return std::format("phGraphFlow({}, {}, {}, {}, {}, {})", picture, uv,
                     out.input("reach", 1), out.input("strokeSize", 1),
                     contours ? "true" : "false", moment);
}

PhShaderDirectionalBlurNode::PhShaderDirectionalBlurNode()
    : PhShaderEffectNode("Directional Blur",
                         {{"radius", "float"}, {"angle", "float"}}) {}
std::string PhShaderDirectionalBlurNode::effect(PhShaderWriter &out,
                                                const std::string &picture,
                                                const std::string &uv) const {
  return std::format("phGraphDirectionalBlur({}, {}, {}, {})", picture, uv,
                     out.input("radius", 1), out.input("angle", 1));
}

PhShaderRadialBlurNode::PhShaderRadialBlurNode()
    : PhShaderEffectNode("Radial Blur",
                         {{"center", "float2"}, {"amount", "float"}}) {}
std::string PhShaderRadialBlurNode::effect(PhShaderWriter &out,
                                           const std::string &picture,
                                           const std::string &uv) const {
  return std::format("phGraphRadialBlur({}, {}, {}, {}, {})", picture, uv,
                     out.input("center", 2), out.input("amount", 1),
                     _around ? "true" : "false");
}

PhShaderTiltShiftNode::PhShaderTiltShiftNode()
    : PhShaderEffectNode("Tilt Shift", {{"place", "float"},
                                        {"bandWidth", "float"},
                                        {"angle", "float"},
                                        {"radius", "float"}}) {}
std::string PhShaderTiltShiftNode::effect(PhShaderWriter &out,
                                          const std::string &picture,
                                          const std::string &uv) const {
  return std::format("phGraphTiltShift({}, {}, {}, {}, {}, {})", picture, uv,
                     out.input("place", 1), out.input("bandWidth", 1),
                     out.input("angle", 1), out.input("radius", 1));
}

PhShaderPosterizeNode::PhShaderPosterizeNode()
    : PhShaderEffectNode(
          "Posterize",
          {{"levels", "float"}, {"dither", "float"}, {"dotSize", "float"}}) {}
std::string PhShaderPosterizeNode::effect(PhShaderWriter &out,
                                          const std::string &picture,
                                          const std::string &uv) const {
  return std::format("phGraphPosterize({}, {}, {}, {}, {})", picture, uv,
                     out.input("levels", 1), out.input("dither", 1),
                     out.input("dotSize", 1));
}

PhShaderPictureMosaicNode::PhShaderPictureMosaicNode()
    : PhShaderEffectNode("Picture Mosaic",
                         {{"count", "float"}, {"tint", "float"}}) {}
std::string PhShaderPictureMosaicNode::effect(PhShaderWriter &out,
                                              const std::string &picture,
                                              const std::string &uv) const {
  return std::format("phGraphPictureMosaic({}, {}, {}, {})", picture, uv,
                     out.input("count", 1), out.input("tint", 1));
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
  PhType<PhShaderGrowNode>("ShaderGrowNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Light parts of the picture grow and dark ones shrink, or the "
                "other way round below 0: an outline out of letters, thin "
                "lines made thick.")
      .property("radius", &PhShaderGrowNode::radius,
                &PhShaderGrowNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description, "How far they grow, in the layer's own size; "
                                 "below 0 they shrink. Exact up to 6.");
  PhType<PhShaderMedianNode>("ShaderMedianNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Specks go and edges stay: against noise, or for a picture "
                "that looks cut out of paper.")
      .property("radius", &PhShaderMedianNode::radius,
                &PhShaderMedianNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How large what goes may be, in the layer's own size: 2 looks at "
            "the 25 pixels around each.");
  PhType<PhShaderStreaksNode>("ShaderStreaksNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Lines of light that run out of what is bright, as a star "
                "filter before a lens has them.")
      .property("threshold", &PhShaderStreaksNode::threshold,
                &PhShaderStreaksNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How bright it is that they come from.")
      .property("length", &PhShaderStreaksNode::length,
                &PhShaderStreaksNode::setLength)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How far they reach, in the layer's own size.")
      .property("lines", &PhShaderStreaksNode::lines,
                &PhShaderStreaksNode::setLines)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "How many lines cross there: 1 is a long one "
                                 "across, 2 a cross, 3 a star.")
      .property("angle", &PhShaderStreaksNode::angle,
                &PhShaderStreaksNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Which way the first one runs: 0 across.")
      .property("strength", &PhShaderStreaksNode::strength,
                &PhShaderStreaksNode::setStrength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How bright they are.");
  PhType<PhShaderLensFlareNode>("ShaderLensFlareNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "What is bright is seen again on the other side of the middle, "
                "and as a ring, as in a lens that faces the light.")
      .property("threshold", &PhShaderLensFlareNode::threshold,
                &PhShaderLensFlareNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How bright it is that makes one.")
      .property("ghosts", &PhShaderLensFlareNode::ghosts,
                &PhShaderLensFlareNode::setGhosts)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "How many pictures of the light there are.")
      .property("spread", &PhShaderLensFlareNode::spread,
                &PhShaderLensFlareNode::setSpread)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How far from the middle the furthest is: at 1 as far as the light "
            "itself, on the other side.")
      .property("halo", &PhShaderLensFlareNode::halo,
                &PhShaderLensFlareNode::setHalo)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How far the ring is from the middle for a light that is there, in "
            "heights of the layer; 0 for none.")
      .property("fringe", &PhShaderLensFlareNode::fringe,
                &PhShaderLensFlareNode::setFringe)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.5)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How far apart the colours are.")
      .property("strength", &PhShaderLensFlareNode::strength,
                &PhShaderLensFlareNode::setStrength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How bright it is.");
  PhType<PhShaderBlockGlitchNode>("ShaderBlockGlitchNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Blocks of the picture jump to where they do not belong, as "
                "when a part of it was lost on the way.")
      .property("amount", &PhShaderBlockGlitchNode::amount,
                &PhShaderBlockGlitchNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How many of them.")
      .property("blockSize", &PhShaderBlockGlitchNode::blockSize,
                &PhShaderBlockGlitchNode::setBlockSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "How high the large ones are, in the layer's own size.")
      .property("rate", &PhShaderBlockGlitchNode::rate,
                &PhShaderBlockGlitchNode::setRate)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How often others do.");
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
  PhType<PhShaderCrtNode>("ShaderCrtNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "An old screen: lines with dark between them, stripes of red, "
                "green and blue, and glass that bulges.")
      .property("lines", &PhShaderCrtNode::lines, &PhShaderCrtNode::setLines)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "How many lines there are down the picture. Finer than two of the "
            "layer's pixels each, they are not seen.")
      .property("curve", &PhShaderCrtNode::curve, &PhShaderCrtNode::setCurve)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much the glass bulges. Beyond it there is nothing, alpha 0.")
      .property("amount", &PhShaderCrtNode::amount, &PhShaderCrtNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much one sees of the lines and the stripes.");
  PhType<PhShaderPixelSortNode>("ShaderPixelSortNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Puts the bright pixels of each row or column in order, from "
                "dark to bright: streaks that run out of what is there. Reads "
                "the picture up to twice Length a pixel, and once more.")
      .property("threshold", &PhShaderPixelSortNode::threshold,
                &PhShaderPixelSortNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "A pixel darker than this stays where it is, and what is sorted "
            "ends there. 0 sorts everything.")
      .property("length", &PhShaderPixelSortNode::length,
                &PhShaderPixelSortNode::setLength)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 256.0)
      .meta(PhMeta::Description,
            "How many are sorted together at most, in the layer's own size: "
            "how long the streaks are, and what they cost.")
      .property("vertical", &PhShaderPixelSortNode::vertical,
                &PhShaderPixelSortNode::setVertical)
      .meta(PhMeta::Description, "Down the columns rather than along the rows.")
      .property("reversed", &PhShaderPixelSortNode::reversed,
                &PhShaderPixelSortNode::setReversed)
      .meta(PhMeta::Description, "From bright to dark.");
  PhType<PhShaderFlowNode>("ShaderFlowNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Draws the picture out along strokes: those of a brush that "
                "follows its contours, or of a noise that flows. Reads it 21 "
                "times a pixel, and along contours 105 times.")
      .beginEnum<PhShaderFlowNode::Follow>("ShaderFlowFollow")
      .value("Contours", PhShaderFlowNode::Follow::Contours)
      .value("Noise", PhShaderFlowNode::Follow::Noise)
      .endEnum()
      .property("follow", &PhShaderFlowNode::follow,
                &PhShaderFlowNode::setFollow)
      .meta(PhMeta::Description, "What the strokes go along: the edges of what "
                                 "is in the picture, or a noise.")
      .property("reach", &PhShaderFlowNode::reach, &PhShaderFlowNode::setReach)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How long the strokes are, in the layer's own size.")
      .property("strokeSize", &PhShaderFlowNode::strokeSize,
                &PhShaderFlowNode::setStrokeSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "How large the bends of the noise are, or how fine the contours "
            "are that count, in the layer's own size.")
      .property("speed", &PhShaderFlowNode::speed, &PhShaderFlowNode::setSpeed)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "follow")
      .meta(PhMeta::EditorVisibleEquals, "Noise")
      .meta(PhMeta::Description,
            "How quickly the noise becomes another. 0 keeps still.");
  PhType<PhShaderDirectionalBlurNode>("ShaderDirectionalBlurNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Blurs along a line, as what moves is in a photograph. Reads "
                "the picture 32 times a pixel.")
      .property("radius", &PhShaderDirectionalBlurNode::radius,
                &PhShaderDirectionalBlurNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far, either way, in the layer's own size.")
      .property("angle", &PhShaderDirectionalBlurNode::angle,
                &PhShaderDirectionalBlurNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Which way, counterclockwise from the right.");
  PhType<PhShaderRadialBlurNode>("ShaderRadialBlurNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Blurs out from a point, as a zoom does, or around it. Reads "
                "the picture 48 times a pixel.")
      .property("center", &PhShaderRadialBlurNode::center,
                &PhShaderRadialBlurNode::setCenter)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The point that stays sharp, from the top left.")
      .property("amount", &PhShaderRadialBlurNode::amount,
                &PhShaderRadialBlurNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How long the streaks are, for how far off "
                                 "they are: 1 is as long as that.")
      .property("around", &PhShaderRadialBlurNode::around,
                &PhShaderRadialBlurNode::setAround)
      .meta(PhMeta::Description, "Around the point rather than out from it.");
  PhType<PhShaderTiltShiftNode>("ShaderTiltShiftNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Sharp in a band across it and blurred beyond, which makes a "
                "street look like a model of one. Reads the picture 64 times a "
                "pixel where it is blurred.")
      .property("place", &PhShaderTiltShiftNode::place,
                &PhShaderTiltShiftNode::setPlace)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How far down the middle of the band is.")
      .property("bandWidth", &PhShaderTiltShiftNode::bandWidth,
                &PhShaderTiltShiftNode::setBandWidth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the band is, for how high the layer is.")
      .property("angle", &PhShaderTiltShiftNode::angle,
                &PhShaderTiltShiftNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How the band is turned, counterclockwise.")
      .property("radius", &PhShaderTiltShiftNode::radius,
                &PhShaderTiltShiftNode::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far the blur reaches at most, in the layer's own size.");
  PhType<PhShaderPosterizeNode>("ShaderPosterizeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "Few levels of each colour, with a pattern of dots between "
                "them if one likes: an old computer's picture. Mosaic makes "
                "its pixels large.")
      .property("levels", &PhShaderPosterizeNode::levels,
                &PhShaderPosterizeNode::setLevels)
      .meta(PhMeta::Min, 2.0)
      .meta(PhMeta::Max, 256.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "How many levels there are of red, of green and of blue.")
      .property("dither", &PhShaderPosterizeNode::dither,
                &PhShaderPosterizeNode::setDither)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How much of what is between two levels is "
                                 "drawn as a pattern of both.")
      .property("dotSize", &PhShaderPosterizeNode::dotSize,
                &PhShaderPosterizeNode::setDotSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "How large a dot of the pattern is, in the layer's own size.");
  PhType<PhShaderPictureMosaicNode>("ShaderPictureMosaicNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "The picture made of itself: small ones side by side, each in "
                "the colour that is there in the large one.")
      .property("count", &PhShaderPictureMosaicNode::count,
                &PhShaderPictureMosaicNode::setCount)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 256.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "How many there are across, and as many down.")
      .property("tint", &PhShaderPictureMosaicNode::tint,
                &PhShaderPictureMosaicNode::setTint)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How much each has of the colour of its "
                                 "place. 0 is the same one over and over.");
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
