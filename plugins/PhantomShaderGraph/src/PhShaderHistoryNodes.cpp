#include "PhShaderHistoryNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

PhShaderHistoryNode::PhShaderHistoryNode(const char *name, bool blend)
    : _blend(blend) {
  setName(name);
  addInput("picture", kPhShaderPicture);
  addInput("seconds", "float");
  addOutput("picture", kPhShaderPicture);
}

void PhShaderHistoryNode::setLongest(float v) {
  change(_longest, std::clamp(v, 0.0f, kLongest), "longest");
}

void PhShaderHistoryNode::setRate(float v) {
  change(_rate, std::clamp(v, 1.0f, 240.0f), "rate");
}

bool PhShaderHistoryNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

int PhShaderHistoryNode::drawMoments(
    PhShaderWriter &out, bool holds,
    const std::function<Moment(const std::string &seconds)> &place) const {
  out.usesTime();
  // What is wired in may come to anything, and what is typed in is known.
  const float reach =
      std::clamp(out.wired("seconds") ? _longest : _seconds, 0.0f, kLongest);
  const int divisor = static_cast<int>(_resolution);
  const int history = out.history(
      "picture", {.divisor = divisor, .seconds = reach, .rate = _rate});
  return out.draw({.divisor = divisor, .data = holdsData(out)}, [&] {
    out.line(std::format("float seconds = clamp({}, 0.0, {});",
                         out.input("seconds", 1), phShaderLiteral({reach}, 1)));
    const Moment moment = place("seconds");
    out.line(std::format("return phGraphHistory({}, {}, {}, {}, {});",
                         out.readHistory(history), moment.uv, moment.seconds,
                         _blend, holds));
  });
}

PhShaderDelayNode::PhShaderDelayNode()
    : PhShaderHistoryNode("Delay", /*blend=*/false) {}
int PhShaderDelayNode::drawPicture(PhShaderWriter &out) const {
  return drawMoments(out, /*holds=*/false, [](const std::string &seconds) {
    return Moment{.uv = "at.uv", .seconds = seconds};
  });
}

PhShaderSlitScanNode::PhShaderSlitScanNode()
    : PhShaderHistoryNode("Slit Scan", /*blend=*/true) {
  addInput("angle", "float");
  addInput("center", "float2");
}
int PhShaderSlitScanNode::drawPicture(PhShaderWriter &out) const {
  return drawMoments(out, /*holds=*/true, [&](const std::string &seconds) {
    const std::string angle = out.input("angle", 1);
    const std::string center = out.input("center", 2);
    out.line(std::format("float way = saturate({});",
                         _pattern == Pattern::Circle
                             ? std::format("phGraphOutwards(at.uv, {})", center)
                             : std::format("phGraphAlong(at.uv, {})", angle)));
    return Moment{
        .uv = _pattern == Pattern::Slit
                  ? std::format("phGraphOnLine(at.uv, {}, {})", center, angle)
                  : "at.uv",
        .seconds =
            std::format("{} * {}", seconds, _reversed ? "(1.0 - way)" : "way")};
  });
}

PH_REGISTRATION {
  PhType<PhShaderHistoryNode>("ShaderHistoryNode")
      .module("ShaderGraph")
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .property("seconds", &PhShaderHistoryNode::seconds,
                &PhShaderHistoryNode::setSeconds)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, static_cast<double>(PhShaderHistoryNode::kLongest))
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far back it goes. The frame before this one is the least "
            "there is.")
      .property("longest", &PhShaderHistoryNode::longest,
                &PhShaderHistoryNode::setLongest)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, static_cast<double>(PhShaderHistoryNode::kLongest))
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "With something wired into Seconds: the most it goes back, "
            "whatever that comes to. Frames are kept for as long.")
      .property("rate", &PhShaderHistoryNode::rate,
                &PhShaderHistoryNode::setRate)
      .meta(PhMeta::Unit, "fps")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 240.0)
      .meta(PhMeta::Description,
            "Frames kept of each second. All of them take video memory, 8 MB "
            "each at 1920x1080: 240 frames and 1 GB are the most, and what "
            "would take more is kept at a lower rate.")
      .property("blend", &PhShaderHistoryNode::blend,
                &PhShaderHistoryNode::setBlend)
      .meta(PhMeta::Description,
            "Between two frames it is some of both, not the nearer one.")
      .property("resolution", &PhShaderHistoryNode::resolution,
                &PhShaderHistoryNode::setResolution)
      .meta(PhMeta::Description,
            "What the frames are kept at, for the layer's own size. Half "
            "takes a quarter of the memory.");
  PhType<PhShaderDelayNode>("ShaderDelayNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderHistoryNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A picture some time later. Wire a noise or another picture "
                "into Seconds, and each place is late by its own time. Its "
                "result is a picture, for Sample to read; nothing, and "
                "see-through, until there was one so long ago. May be a part "
                "of what is wired into it, for an echo. What reads it is "
                "redrawn all the time.");
  PhType<PhShaderSlitScanNode>("ShaderSlitScanNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderHistoryNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A picture that is of another moment at each place, so that "
                "what moves in it bends and stretches. Its result is a "
                "picture, for Sample to read. What reads it is redrawn all the "
                "time.")
      .beginEnum<PhShaderSlitScanNode::Pattern>("ShaderSlitScanPattern")
      .value("Line", PhShaderSlitScanNode::Pattern::Line)
      .value("Circle", PhShaderSlitScanNode::Pattern::Circle)
      .value("Slit", PhShaderSlitScanNode::Pattern::Slit)
      .endEnum()
      .property("pattern", &PhShaderSlitScanNode::pattern,
                &PhShaderSlitScanNode::setPattern)
      .meta(PhMeta::Description,
            "Line is later and later from one side to the other, Circle out "
            "from the centre. Slit shows a single line of the picture, the one "
            "through the centre, as it was at one moment after the other.")
      .property("angle", &PhShaderSlitScanNode::angle,
                &PhShaderSlitScanNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "The way it gets later, counterclockwise: 0 to the right, 270 "
            "down.")
      .property("center", &PhShaderSlitScanNode::center,
                &PhShaderSlitScanNode::setCenter)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The middle of Circle, and where the line of Slit is: 0 to 1 "
            "across the layer, from the top left.")
      .property("reversed", &PhShaderSlitScanNode::reversed,
                &PhShaderSlitScanNode::setReversed)
      .meta(PhMeta::Description, "The other end is the late one.");
}
