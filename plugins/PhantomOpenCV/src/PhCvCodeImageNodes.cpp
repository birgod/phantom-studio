#include "PhCvCodeImageNodes.hpp"

#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace {

constexpr int kMostPixels = 256;
constexpr int kMostMargin = 64;

} // namespace

#define PH_CODE_FIELD(Class, Type, Setter, member, name, limit)                \
  void Class::Setter(Type value) {                                             \
    value = limit;                                                             \
    if (member == value)                                                       \
      return;                                                                  \
    member = value;                                                            \
    notifyPropertyChanged(name);                                               \
  }

// ── Make Marker ───────────────────────────────────────────────────────────

PhCvMakeMarkerNode::PhCvMakeMarkerNode() {
  setName("Make Marker");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("marker", "number");
  addOutput("image", "image");
  addOutput("error", "string");
}

PH_CODE_FIELD(PhCvMakeMarkerNode, PhCvMarkerSet, setMarkerSet, _set,
              "markerSet", value)
PH_CODE_FIELD(PhCvMakeMarkerNode, int, setMarker, _marker, "marker",
              std::max(value, 0))
PH_CODE_FIELD(PhCvMakeMarkerNode, int, setPixels, _pixels, "pixels",
              std::clamp(value, 1, kMostPixels))
PH_CODE_FIELD(PhCvMakeMarkerNode, int, setMargin, _margin, "margin",
              std::clamp(value, 0, kMostMargin))

void PhCvMakeMarkerNode::process() {
  const PhVariant &wired = findInput("marker")->value();
  const int count = phCvMarkersIn(_set);
  double id = _marker;
  if (wired.isValid() && !wired.isNull())
    id = std::floor(wired.toDouble());
  std::shared_ptr<PhImage> image;
  if (id >= 0.0 && id < count)
    image = phCvMarkerImage(_set, static_cast<int>(id), _pixels, _margin);
  findOutput("image")->setValue(image ? PhVariant(image) : PhVariant());
  findOutput("error")->setValue(
      image ? std::string()
            : std::format("This set has the markers 0 to {}.", count - 1));
}

// ── Make QR Code ──────────────────────────────────────────────────────────

PhCvMakeQrCodeNode::PhCvMakeQrCodeNode() {
  setName("Make QR Code");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("image", "image");
  addOutput("error", "string");
}

void PhCvMakeQrCodeNode::setText(const std::string &text) {
  if (_text == text)
    return;
  _text = text;
  notifyPropertyChanged("text");
}

PH_CODE_FIELD(PhCvMakeQrCodeNode, PhCvQrCorrection, setCorrection, _correction,
              "correction", value)
PH_CODE_FIELD(PhCvMakeQrCodeNode, int, setPixels, _pixels, "pixels",
              std::clamp(value, 1, kMostPixels))
PH_CODE_FIELD(PhCvMakeQrCodeNode, int, setMargin, _margin, "margin",
              std::clamp(value, 0, kMostMargin))
#undef PH_CODE_FIELD

void PhCvMakeQrCodeNode::process() {
  const PhVariant &wired = findInput("text")->value();
  const std::string text =
      wired.isValid() && !wired.isNull() ? phValueText(wired) : _text;
  const auto image = phCvQrImage(text, _correction, _pixels, _margin);
  findOutput("image")->setValue(image ? PhVariant(image) : PhVariant());
  findOutput("error")->setValue(
      image || text.empty()
          ? std::string()
          : std::string("This text is too long for a QR code: shorten it, or "
                        "lower the correction."));
}

PH_REGISTRATION {
  PhType<PhCvMakeMarkerNode>("CvMakeMarkerNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Make Marker")
      .typeMeta(PhMeta::Description,
                "A picture of a marker that Find Markers finds, to print or to "
                "show.")
      .property("markerSet", &PhCvMakeMarkerNode::markerSet,
                &PhCvMakeMarkerNode::setMarkerSet)
      .meta(PhMeta::Description, "The set Find Markers is to look for.")
      .property("marker", &PhCvMakeMarkerNode::marker,
                &PhCvMakeMarkerNode::setMarker)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Its id, from 0. The input is used instead when it is wired.")
      .property("pixels", &PhCvMakeMarkerNode::pixels,
                &PhCvMakeMarkerNode::setPixels)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostPixels)
      .meta(PhMeta::Description, "Pixels along each of its squares.")
      .property("margin", &PhCvMakeMarkerNode::margin,
                &PhCvMakeMarkerNode::setMargin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostMargin)
      .meta(PhMeta::Description,
            "White squares round it. Without any it is not found on a dark "
            "ground.");

  PhEnum<PhCvQrCorrection>("CvQrCorrection")
      .module("OpenCV")
      .value("Low", PhCvQrCorrection::Low)
      .value("Medium", PhCvQrCorrection::Medium)
      .value("Quartile", PhCvQrCorrection::Quartile)
      .value("High", PhCvQrCorrection::High);

  PhType<PhCvMakeQrCodeNode>("CvMakeQrCodeNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Make QR Code")
      .typeMeta(PhMeta::Description,
                "A text or an address as a QR code, for phones or Find Codes "
                "to read.")
      .property("text", &PhCvMakeQrCodeNode::text, &PhCvMakeQrCodeNode::setText)
      .meta(PhMeta::Description,
            "What it says. The input is used instead when it is wired.")
      .property("correction", &PhCvMakeQrCodeNode::correction,
                &PhCvMakeQrCodeNode::setCorrection)
      .meta(PhMeta::Description,
            "How much of it may be dirty or hidden: about 7, 15, 25 or 30 %. "
            "More makes a finer pattern for the same text.")
      .property("pixels", &PhCvMakeQrCodeNode::pixels,
                &PhCvMakeQrCodeNode::setPixels)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostPixels)
      .meta(PhMeta::Description, "Pixels along each of its squares.")
      .property("margin", &PhCvMakeQrCodeNode::margin,
                &PhCvMakeQrCodeNode::setMargin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostMargin)
      .meta(PhMeta::Description,
            "White squares round it. Readers are promised 4.");
}
