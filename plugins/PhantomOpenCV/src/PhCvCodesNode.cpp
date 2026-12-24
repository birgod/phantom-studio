#include "PhCvCodesNode.hpp"

#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhImagePainter.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhListValue.hpp>
#include <ml/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include "PhCvCodes.hpp"
#include "PhCvPresence.hpp"

#include <algorithm>
#include <optional>
#include <set>

namespace {

// What a look at a picture depends on: the same again reads the same again.
struct Look {
  std::shared_ptr<const PhImage> picture;
  bool qrCodes = true;
  bool barcodes = true;
  int enlarge = 1;

  bool operator==(const Look &) const = default;
};

} // namespace

struct PhCvCodesNode::Impl {
  PhCvCodeOptions options;
  float lostTime = 1.0f;

  // The job's.
  std::optional<Look> look;
  int64_t lookNs = 0;
  std::vector<PhCvCode> codes;
  std::shared_ptr<PhImage> shown;

  PhCvPresence<std::string> presence;
};

PhCvCodesNode::PhCvCodesNode() : _impl(std::make_unique<Impl>()) {
  setName("Find Codes");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("text", "string");
  addOutput("texts", "any");
  addOutput("kinds", "any");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("outlines", "tensor");
  addOutput("outlineCodes", "tensor");
  addOutput("code", "string");
  addExecOutput("appeared");
  addExecOutput("disappeared");
}

PhCvCodesNode::~PhCvCodesNode() {
  // The job reads what is about to go.
  onStop();
}

#define PH_CODES_FIELD(Type, Getter, Setter, member, name, limit)              \
  Type PhCvCodesNode::Getter() const { return _impl->member; }                 \
  void PhCvCodesNode::Setter(Type value) {                                     \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_CODES_FIELD(bool, qrCodes, setQrCodes, options.qrCodes, "qrCodes", value)
PH_CODES_FIELD(bool, barcodes, setBarcodes, options.barcodes, "barcodes", value)
PH_CODES_FIELD(int, enlarge, setEnlarge, options.enlarge, "enlarge",
               std::clamp(value, 1, 4))
PH_CODES_FIELD(float, lostTime, setLostTime, lostTime, "lostTime",
               std::max(value, 0.0f))
#undef PH_CODES_FIELD

bool PhCvCodesNode::needsGraphTick() const {
  return PhAsyncGraphNode::needsGraphTick() || _impl->presence.isBusy();
}

bool PhCvCodesNode::prepareJob() {
  Look look{findInput("image")->value().getAs<PhImage>(),
            _impl->options.qrCodes, _impl->options.barcodes,
            _impl->options.enlarge};
  if (_impl->look == look)
    return false;
  _impl->look = std::move(look);
  _impl->lookNs = PhHostClock::now();
  return true;
}

void PhCvCodesNode::runJob() {
  _impl->codes.clear();
  _impl->shown = nullptr;
  const Look &look = *_impl->look;
  if (!look.picture)
    return;
  _impl->codes =
      phCvFindCodes(*look.picture, {look.qrCodes, look.barcodes, look.enlarge});
  _impl->shown = PhImageOps::convert(*look.picture, PhPixelFormat::RGBA8);
  if (_impl->shown) {
    const PhImagePainter painter{_impl->shown->data(), _impl->shown->width(),
                                 _impl->shown->height()};
    for (const PhCvCode &code : _impl->codes)
      code.quad.paint(painter);
  }
}

void PhCvCodesNode::publishResult() {
  PhValueList texts, kinds;
  std::set<std::string> present;
  std::vector<float> corners, owners;
  for (size_t i = 0; i < _impl->codes.size(); ++i) {
    const PhCvCode &code = _impl->codes[i];
    texts.emplace_back(code.text);
    kinds.emplace_back(code.kind);
    present.insert(code.text);
    for (const PhVector2f &corner : code.quad.corners)
      corners.insert(corners.end(), {corner.x(), corner.y()});
    owners.insert(owners.end(), 4, static_cast<float>(i));
  }
  findOutput("text")->setValue(
      _impl->codes.empty() ? std::string() : _impl->codes.front().text);
  findOutput("texts")->setValue(phListValue(std::move(texts)));
  findOutput("kinds")->setValue(phListValue(std::move(kinds)));
  findOutput("count")->setValue(static_cast<double>(_impl->codes.size()));
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  const auto count = static_cast<int64_t>(owners.size());
  findOutput("outlines")
      ->setValue(
          count ? PhVariant(PhTensor::fromFloats({count, 2}, corners.data()))
                : PhVariant());
  findOutput("outlineCodes")
      ->setValue(count ? PhVariant(PhTensor::fromFloats({count}, owners.data()))
                       : PhVariant());
  _impl->presence.see(present, _impl->lookNs);
}

void PhCvCodesNode::onProcessTick() {
  _impl->presence.expire(PhHostClock::now(),
                         static_cast<int64_t>(_impl->lostTime * 1e9));
  // One a step: `code` is one text.
  if (const auto news = _impl->presence.takeNews()) {
    findOutput("code")->setValue(news->first);
    trigger(news->second ? "appeared" : "disappeared");
  }
}

void PhCvCodesNode::onAsyncReset() {
  _impl->look.reset();
  _impl->presence.clear();
}

PH_REGISTRATION {
  PhType<PhCvCodesNode>("CvCodesNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhAsyncGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Find Codes")
      .typeMeta(PhMeta::Description,
                "Reads the QR codes and barcodes (EAN, UPC) in a picture. Make "
                "QR Code makes one.")
      .property("qrCodes", &PhCvCodesNode::qrCodes, &PhCvCodesNode::setQrCodes)
      .meta(PhMeta::Description, "Look for QR codes.")
      .property("barcodes", &PhCvCodesNode::barcodes,
                &PhCvCodesNode::setBarcodes)
      .meta(PhMeta::Description,
            "Look for the barcodes on goods: EAN-13, EAN-8, UPC-A, UPC-E.")
      .property("enlarge", &PhCvCodesNode::enlarge, &PhCvCodesNode::setEnlarge)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::EditorVisibleWhen, "qrCodes")
      .meta(PhMeta::Description,
            "Look for QR codes in the picture this many times as large, too: "
            "for small or far ones, whose squares are 2 or 3 pixels. 2 takes "
            "about 4 times as long.")
      .property("lostTime", &PhCvCodesNode::lostTime,
                &PhCvCodesNode::setLostTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds a code has to be out of view before it counts as gone, "
            "and as new when it comes back.");
}
