#include "PhDetectObjectsNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhImagePainter.hpp"
#include "PhMlBackend.hpp"
#include "PhModelResource.hpp"
#include "PhObjectDetection.hpp"
#include "PhReflection.hpp"
#include "PhString.hpp"
#include "PhTensor.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

constexpr int64_t kColumns = 6;

std::vector<std::string> classList(const std::string &classes) {
  std::vector<std::string> names;
  for (const auto part : PhString::split(classes, ','))
    if (const auto name = PhString::trim(part); !name.empty())
      names.push_back(PhString::toLower(name));
  return names;
}

// A colour for each class, the same every time.
PhImagePainter::Colour colourOf(int label) {
  static constexpr PhImagePainter::Colour kColours[] = {
      {255, 64, 64},  {64, 220, 64},  {64, 128, 255}, {255, 200, 0},
      {255, 64, 255}, {0, 220, 220},  {255, 140, 0},  {160, 90, 255}};
  return kColours[static_cast<size_t>(label) % std::size(kColours)];
}

} // namespace

struct PhDetectObjectsNode::Impl {
  PhRef<PhModelResource> model;
  float minScore = 0.1f;
  float overlap = 0.45f;
  std::string classes;
  int inputSize = 0;
  bool imageNet = false;

  // The job's.
  std::shared_ptr<PhModelResource> jobModel;
  float jobMinScore = 0.1f;
  float jobOverlap = 0.45f;
  int jobInputSize = 0;
  bool jobImageNet = false;
  std::vector<std::string> jobClasses;
  std::string loadedPath;
  std::unique_ptr<PhObjectDetector> detector;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::shared_ptr<PhTensor> found;
  int count = 0;
  double milliseconds = 0.0;
  std::shared_ptr<PhImage> shown;
  std::string error;
};

PhDetectObjectsNode::PhDetectObjectsNode() : _impl(std::make_unique<Impl>()) {
  setName("Detect Objects");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("detections", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("milliseconds", "number");
  addOutput("error", "string");
  addExecOutput("done");
}

PhDetectObjectsNode::~PhDetectObjectsNode() = default;

PhRef<PhModelResource> PhDetectObjectsNode::getModel() const {
  return _impl->model;
}
void PhDetectObjectsNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
float PhDetectObjectsNode::getMinScore() const { return _impl->minScore; }
void PhDetectObjectsNode::setMinScore(float score) {
  score = std::clamp(score, 0.0f, 1.0f);
  if (_impl->minScore == score)
    return;
  _impl->minScore = score;
  notifyPropertyChanged("minScore");
}
float PhDetectObjectsNode::getOverlap() const { return _impl->overlap; }
void PhDetectObjectsNode::setOverlap(float overlap) {
  overlap = std::clamp(overlap, 0.0f, 1.0f);
  if (_impl->overlap == overlap)
    return;
  _impl->overlap = overlap;
  notifyPropertyChanged("overlap");
}
const std::string &PhDetectObjectsNode::getClasses() const {
  return _impl->classes;
}
void PhDetectObjectsNode::setClasses(const std::string &classes) {
  if (_impl->classes == classes)
    return;
  _impl->classes = classes;
  notifyPropertyChanged("classes");
}

int PhDetectObjectsNode::getInputSize() const { return _impl->inputSize; }
void PhDetectObjectsNode::setInputSize(int size) {
  size = std::max(size, 0);
  if (_impl->inputSize == size)
    return;
  _impl->inputSize = size;
  notifyPropertyChanged("inputSize");
}
bool PhDetectObjectsNode::getImageNetValues() const { return _impl->imageNet; }
void PhDetectObjectsNode::setImageNetValues(bool imageNet) {
  if (_impl->imageNet == imageNet)
    return;
  _impl->imageNet = imageNet;
  notifyPropertyChanged("imageNetValues");
}

bool PhDetectObjectsNode::prepareJob() {
  auto picture = findInput("image")->value().getAs<PhImage>();
  if (!picture)
    return false;
  const uint64_t revision = getPropertyRevision();
  if (picture.get() == _impl->lastPicture && revision == _impl->lastRevision)
    return false;
  _impl->lastPicture = picture.get();
  _impl->lastRevision = revision;
  _impl->picture = std::move(picture);
  _impl->jobModel = _impl->model.shared();
  _impl->jobMinScore = _impl->minScore;
  _impl->jobOverlap = _impl->overlap;
  _impl->jobClasses = classList(_impl->classes);
  _impl->jobInputSize = _impl->inputSize;
  _impl->jobImageNet = _impl->imageNet;
  return true;
}

void PhDetectObjectsNode::runJob() {
  _impl->found = nullptr;
  _impl->shown = nullptr;
  _impl->count = 0;
  _impl->error.clear();
  const std::string path =
      _impl->jobModel ? _impl->jobModel->path() : std::string();
  if (path != _impl->loadedPath || !_impl->detector) {
    _impl->loadedPath = path;
    _impl->detector.reset();
    if (path.empty()) {
      _impl->error = "Choose a detector model (.onnx: YOLOX or RT-DETR).";
      return;
    }
    auto session = _impl->jobModel->openWorkerSession();
    if (!session) {
      _impl->error = "The model does not load (an ML backend such as ONNX "
                     "Runtime may be off).";
      return;
    }
    _impl->detector = std::make_unique<PhObjectDetector>(std::move(session));
  }
  if (!_impl->detector->isValid()) {
    _impl->error = _impl->detector->problem();
    return;
  }
  _impl->detector->setFreeInputSize(_impl->jobInputSize);
  _impl->detector->setImageNetValues(_impl->jobImageNet);
  const PhPixelFormat format = _impl->picture->format();
  const auto picture =
      format == PhPixelFormat::RGB8 || format == PhPixelFormat::RGBA8
          ? std::shared_ptr<const PhImage>(_impl->picture)
          : PhImageOps::convert(*_impl->picture, PhPixelFormat::RGB8);
  if (!picture) {
    _impl->error = "The picture cannot be read.";
    return;
  }

  const auto began = std::chrono::steady_clock::now();
  std::vector<PhDetection> found =
      _impl->detector->detect(*picture, _impl->jobMinScore, _impl->jobOverlap);
  _impl->milliseconds = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - began)
                            .count();
  if (!_impl->jobClasses.empty())
    std::erase_if(found, [&](const PhDetection &d) {
      return std::ranges::find(_impl->jobClasses,
                               std::string(phCocoLabel(d.label))) ==
             _impl->jobClasses.end();
    });
  // Of boxes on one thing only the surest: YOLOX's decode has done so
  // already, a DETR's queries have not.
  const std::vector<PhDetection> kept =
      phKeepSurest(std::move(found), _impl->jobOverlap);

  const int w = picture->width(), h = picture->height();
  std::vector<float> rows;
  rows.reserve(kept.size() * kColumns);
  _impl->shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
  for (const PhDetection &d : kept) {
    rows.insert(rows.end(), {d.x, d.y, d.width, d.height, d.score,
                             static_cast<float>(d.label)});
    if (!_impl->shown)
      continue;
    const PhImagePainter paint{_impl->shown->data(), w, h};
    const float x0 = std::clamp(d.x, 0.0f, static_cast<float>(w - 1));
    const float y0 = std::clamp(d.y, 0.0f, static_cast<float>(h - 1));
    const float x1 = std::clamp(d.x + d.width, 0.0f, static_cast<float>(w - 1));
    const float y1 =
        std::clamp(d.y + d.height, 0.0f, static_cast<float>(h - 1));
    // Thick for the sure, thin for the unsure.
    const int thickness = d.score >= 0.5f ? 2 : 1;
    const auto colour = colourOf(d.label);
    paint.line(x0, y0, x1, y0, thickness, colour);
    paint.line(x1, y0, x1, y1, thickness, colour);
    paint.line(x1, y1, x0, y1, thickness, colour);
    paint.line(x0, y1, x0, y0, thickness, colour);
  }
  _impl->count = static_cast<int>(kept.size());
  if (!kept.empty())
    _impl->found = PhTensor::fromFloats(
        {static_cast<int64_t>(kept.size()), kColumns}, rows.data());
}

void PhDetectObjectsNode::publishResult() {
  findOutput("detections")
      ->setValue(_impl->found ? PhVariant(_impl->found) : PhVariant());
  findOutput("count")->setValue(static_cast<double>(_impl->count));
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  findOutput("milliseconds")->setValue(_impl->milliseconds);
  findOutput("error")->setValue(_impl->error);
  if (_impl->error.empty())
    trigger("done");
}

void PhDetectObjectsNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
}

PH_REGISTRATION {
  PhType<PhDetectObjectsNode>("DetectObjectsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Detect Objects"))
      .property("model", &PhDetectObjectsNode::getModel,
                &PhDetectObjectsNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The detector (.onnx): YOLOX as Megvii's export_onnx.py exports "
            "it, or the RT-DETR family (RT-DETRv2 / v4, D-FINE, DEIM) with "
            "the postprocessor in the graph.")
      .property("minScore", &PhDetectObjectsNode::getMinScore,
                &PhDetectObjectsNode::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Less sure than this is left out. Low (0.1) when Track Detections "
            "follows: it uses the unsure ones to carry tracks on.")
      .property("overlap", &PhDetectObjectsNode::getOverlap,
                &PhDetectObjectsNode::setOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Boxes overlapping more than this (intersection over union) are "
            "one thing, whatever class each says: the surest is kept.")
      .property("classes", &PhDetectObjectsNode::getClasses,
                &PhDetectObjectsNode::setClasses)
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"car, truck, bus\"); "
            "empty keeps all.")
      .property("inputSize", &PhDetectObjectsNode::getInputSize,
                &PhDetectObjectsNode::setInputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "For a DETR exported with its picture's size left free: the "
            "square it is given, as its preprocessor_config says (RF-DETR-S "
            "512, -M 576). 0 is 640. A model of a fixed size ignores it.")
      .property("imageNetValues", &PhDetectObjectsNode::getImageNetValues,
                &PhDetectObjectsNode::setImageNetValues)
      .meta(PhMeta::Description,
            "For a bare DETR head whose graph does not normalise the picture "
            "(preprocessor_config's do_normalize true): less ImageNet's mean "
            "over its deviation, not 0..1.");
}
