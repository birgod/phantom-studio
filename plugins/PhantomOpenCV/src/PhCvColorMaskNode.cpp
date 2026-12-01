#include "PhCvColorMaskNode.hpp"

#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"

#include <algorithm>
#include <cmath>

#include <opencv2/imgproc.hpp>

namespace {

// OpenCV's 8-bit hue: 0..179, two degrees a step.
constexpr float kHueSteps = 180.0f;

float hueOf(const PhColor &color) {
  const float r = color.r, g = color.g, b = color.b;
  const float high = std::max({r, g, b});
  const float span = high - std::min({r, g, b});
  if (span <= 0.0f)
    return 0.0f;
  float hue;
  if (high == r)
    hue = std::fmod((g - b) / span, 6.0f);
  else if (high == g)
    hue = (b - r) / span + 2.0f;
  else
    hue = (r - g) / span + 4.0f;
  hue *= 60.0f;
  return hue < 0.0f ? hue + 360.0f : hue;
}

} // namespace

struct PhCvColorMaskNode::Impl {
  PhColor color{1.0f, 0.0f, 0.0f};
  float hueRange = 15.0f;
  float minSaturation = 0.45f;
  float minValue = 0.25f;
  int clean = 2;
};

PhCvColorMaskNode::PhCvColorMaskNode() : _impl(std::make_unique<Impl>()) {
  setName("Color Mask");
  addInput("image", "image");
  addOutput("mask", "image");
}

PhCvColorMaskNode::~PhCvColorMaskNode() = default;

#define PH_COLOR_MASK_SETTER(Name, Type, member, name, ...)                    \
  void PhCvColorMaskNode::set##Name(Type value) {                              \
    value = __VA_ARGS__;                                                       \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }

PhColor PhCvColorMaskNode::getColor() const { return _impl->color; }
void PhCvColorMaskNode::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}
float PhCvColorMaskNode::getHueRange() const { return _impl->hueRange; }
PH_COLOR_MASK_SETTER(HueRange, float, hueRange, "hueRange",
                     std::clamp(value, 0.0f, 180.0f))
float PhCvColorMaskNode::getMinSaturation() const {
  return _impl->minSaturation;
}
PH_COLOR_MASK_SETTER(MinSaturation, float, minSaturation, "minSaturation",
                     std::clamp(value, 0.0f, 1.0f))
float PhCvColorMaskNode::getMinValue() const { return _impl->minValue; }
PH_COLOR_MASK_SETTER(MinValue, float, minValue, "minValue",
                     std::clamp(value, 0.0f, 1.0f))
int PhCvColorMaskNode::getClean() const { return _impl->clean; }
PH_COLOR_MASK_SETTER(Clean, int, clean, "clean", std::clamp(value, 0, 50))

#undef PH_COLOR_MASK_SETTER

void PhCvColorMaskNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  const cv::Mat mat = src ? PhCv::toMat(*src) : cv::Mat();
  if (mat.empty() || mat.channels() < 3) {
    if (!outs.empty())
      outs[0]->setValue(PhVariant());
    return;
  }

  cv::Mat rgb = mat, hsv;
  if (mat.channels() == 4)
    cv::cvtColor(mat, rgb, cv::COLOR_RGBA2RGB);
  cv::cvtColor(rgb, hsv, cv::COLOR_RGB2HSV);

  const Impl &p = *_impl;
  const int centre =
      static_cast<int>(std::lround(hueOf(p.color) / 2.0f)) % 180;
  const int half = static_cast<int>(std::lround(p.hueRange / 2.0f));
  const int s = static_cast<int>(std::lround(p.minSaturation * 255.0f));
  const int v = static_cast<int>(std::lround(p.minValue * 255.0f));
  const int low = centre - half, high = centre + half;

  cv::Mat mask;
  if (half >= 90) {
    cv::inRange(hsv, cv::Scalar(0, s, v), cv::Scalar(179, 255, 255), mask);
  } else {
    // Red sits on the seam of the hue circle: two spans.
    const auto span = [&](int from, int to) {
      cv::Mat part;
      cv::inRange(hsv, cv::Scalar(from, s, v), cv::Scalar(to, 255, 255), part);
      return part;
    };
    if (low < 0)
      cv::bitwise_or(span(0, high), span(low + kHueSteps, 179), mask);
    else if (high > 179)
      cv::bitwise_or(span(low, 179), span(0, high - kHueSteps), mask);
    else
      mask = span(low, high);
  }

  if (p.clean > 0) {
    const cv::Mat kernel = cv::getStructuringElement(
        cv::MORPH_ELLIPSE, cv::Size(2 * p.clean + 1, 2 * p.clean + 1));
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel);
  }

  if (!outs.empty())
    outs[0]->setValue(PhVariant(PhCv::toImage(mask)));
}

PH_REGISTRATION {
  PhType<PhCvColorMaskNode>("CvColorMaskNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta(PhMeta::Description,
                 "White where the picture is of one colour (by hue, vivid and "
                 "bright enough), black elsewhere: what Find Blobs looks in "
                 "to find coloured things.")
      .property("color", &PhCvColorMaskNode::getColor,
                &PhCvColorMaskNode::setColor)
      .meta(PhMeta::Description,
            "The colour to find; only its hue counts. A pin takes #rrggbb.")
      .property("hueRange", &PhCvColorMaskNode::getHueRange,
                &PhCvColorMaskNode::setHueRange)
      .meta(PhMeta::Description,
            "How far from the colour's hue still counts, in degrees either "
            "way.")
      .property("minSaturation", &PhCvColorMaskNode::getMinSaturation,
                &PhCvColorMaskNode::setMinSaturation)
      .meta(PhMeta::Description,
            "How vivid a pixel must be, 0..1: white, grey and pale grounds "
            "fall below it.")
      .property("minValue", &PhCvColorMaskNode::getMinValue,
                &PhCvColorMaskNode::setMinValue)
      .meta(PhMeta::Description,
            "How bright a pixel must be, 0..1: shadows fall below it.")
      .property("clean", &PhCvColorMaskNode::getClean,
                &PhCvColorMaskNode::setClean)
      .meta(PhMeta::Description,
            "Specks smaller than this many pixels are taken out and holes as "
            "small filled in. 0 leaves the mask as found.");
}
