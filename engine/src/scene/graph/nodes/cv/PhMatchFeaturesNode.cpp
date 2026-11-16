#include "scene/graph/nodes/cv/PhMatchFeaturesNode.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

namespace {

// The two pictures side by side, the matches joined across.
std::shared_ptr<PhImage> sideBySide(const PhImage &first, const PhImage &second,
                                    const std::vector<float> &matches) {
  const auto a = PhImageOps::convert(first, PhPixelFormat::RGBA8);
  const auto b = PhImageOps::convert(second, PhPixelFormat::RGBA8);
  if (!a || !b)
    return nullptr;
  auto out = std::make_shared<PhImage>(a->width() + b->width(),
                                       std::max(a->height(), b->height()),
                                       PhPixelFormat::RGBA8);
  out->fill(0, 0, 0, 255);
  for (int y = 0; y < a->height(); ++y)
    std::copy_n(a->data() + static_cast<size_t>(y) * a->width() * 4,
                a->width() * 4,
                out->data() + static_cast<size_t>(y) * out->width() * 4);
  for (int y = 0; y < b->height(); ++y)
    std::copy_n(
        b->data() + static_cast<size_t>(y) * b->width() * 4, b->width() * 4,
        out->data() + (static_cast<size_t>(y) * out->width() + a->width()) * 4);
  const PhImagePainter paint{out->data(), out->width(), out->height()};
  const size_t count = matches.size() / 4;
  const size_t step = std::max<size_t>(count / 300, 1);
  for (size_t i = 0; i < count; i += step) {
    const PhImagePainter::Colour colour = {
        static_cast<uint8_t>(80 + (i * 97) % 176),
        static_cast<uint8_t>(80 + (i * 53) % 176),
        static_cast<uint8_t>(80 + (i * 29) % 176)};
    paint.line(matches[4 * i], matches[4 * i + 1],
               matches[4 * i + 2] + static_cast<float>(a->width()),
               matches[4 * i + 3], 1, colour);
  }
  return out;
}

} // namespace

struct PhMatchFeaturesNode::Impl {
  std::shared_ptr<PhImage> first;
  std::shared_ptr<PhImage> second;
  const PhImage *lastFirst = nullptr;
  const PhImage *lastSecond = nullptr;
  std::vector<float> matches;
  std::shared_ptr<PhImage> picture;
  std::string error;
};

PhMatchFeaturesNode::PhMatchFeaturesNode() : _impl(std::make_unique<Impl>()) {
  setName("Match Features");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("first", "image");
  addInput("second", "image");
  addOutput("matches", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhMatchFeaturesNode::~PhMatchFeaturesNode() = default;

bool PhMatchFeaturesNode::prepareJob() {
  auto *a = findInput("first");
  auto *b = findInput("second");
  auto first = a ? a->value().getAs<PhImage>() : nullptr;
  auto second = b ? b->value().getAs<PhImage>() : nullptr;
  if (!first || !second ||
      (first.get() == _impl->lastFirst && second.get() == _impl->lastSecond))
    return false;
  _impl->lastFirst = first.get();
  _impl->lastSecond = second.get();
  _impl->first = std::move(first);
  _impl->second = std::move(second);
  return true;
}

void PhMatchFeaturesNode::runJob() {
  _impl->matches.clear();
  _impl->picture = nullptr;
  _impl->error.clear();
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider()) {
    _impl->error = "Nothing here can compare pictures: this needs a "
                   "calibration plugin (PhantomOpenCV).";
    return;
  }
  const auto found = server->matchPictures({_impl->first, _impl->second});
  for (const PhPictureMatches &pair : found) {
    if (pair.a != 0 || pair.b != 1)
      continue;
    const size_t count = std::min(pair.inA.size(), pair.inB.size());
    for (size_t i = 0; i < count; ++i)
      _impl->matches.insert(
          _impl->matches.end(),
          {pair.inA[i].x(), pair.inA[i].y(), pair.inB[i].x(), pair.inB[i].y()});
  }
  if (_impl->matches.empty())
    _impl->error = "The pictures have nothing in common that can be told "
                   "apart.";
  _impl->picture = sideBySide(*_impl->first, *_impl->second, _impl->matches);
}

void PhMatchFeaturesNode::publishResult() {
  const auto count = static_cast<int64_t>(_impl->matches.size() / 4);
  findOutput("matches")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, 4}, _impl->matches.data()))
            : PhVariant());
  findOutput("count")->setValue(static_cast<double>(count));
  findOutput("image")->setValue(_impl->picture ? PhVariant(_impl->picture)
                                               : PhVariant());
  findOutput("error")->setValue(_impl->error);
  trigger("done");
}

void PhMatchFeaturesNode::onAsyncReset() {
  _impl->lastFirst = _impl->lastSecond = nullptr;
  _impl->first = _impl->second = nullptr;
}

PH_REGISTRATION {
  PhType<PhMatchFeaturesNode>("MatchFeaturesNode")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Match Features"));
}
