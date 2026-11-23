#include "scene/graph/nodes/cv/PhSegmentNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhString.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhSegmentation.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <chrono>

namespace {

constexpr int64_t kColumns = 6;

std::vector<std::string> classList(const std::string &classes) {
  std::vector<std::string> names;
  for (const auto part : PhString::split(classes, ','))
    if (const auto name = PhString::trim(part); !name.empty())
      names.push_back(PhString::toLower(name));
  return names;
}

} // namespace

struct PhSegmentNode::Impl {
  PhRef<PhModelResource> model;
  float minScore = 0.5f;
  int minPixels = 64;
  std::string classes;
  int inputSize = 0;

  // The job's.
  std::shared_ptr<PhModelResource> jobModel;
  float jobMinScore = 0.5f;
  int jobMinPixels = 64;
  std::vector<std::string> jobClasses;
  int jobInputSize = 0;
  std::string loadedPath;
  // The model's version the segmenter was opened at: an edit (its device, its
  // backend) or a reload opens it again. Only then -- a model that does not
  // load is tried once, not for every picture.
  uint64_t loadedVersion = 0;
  std::unique_ptr<PhSegmenter> segmenter;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;

  std::shared_ptr<PhTensor> found;
  int count = 0;
  std::shared_ptr<PhImage> labels, mask, shown;
  std::vector<std::string> names;
  double milliseconds = 0.0;
  std::string error;
};

PhSegmentNode::PhSegmentNode() : _impl(std::make_unique<Impl>()) {
  setName("Segment");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("segments", "tensor");
  addOutput("count", "number");
  addOutput("labels", "image");
  addOutput("mask", "image");
  addOutput("image", "image");
  addOutput("names", "string");
  addOutput("milliseconds", "number");
  addOutput("error", "string");
  addExecOutput("done");
}

PhSegmentNode::~PhSegmentNode() = default;

PhRef<PhModelResource> PhSegmentNode::getModel() const { return _impl->model; }
void PhSegmentNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
float PhSegmentNode::getMinScore() const { return _impl->minScore; }
void PhSegmentNode::setMinScore(float score) {
  score = std::clamp(score, 0.0f, 1.0f);
  if (_impl->minScore == score)
    return;
  _impl->minScore = score;
  notifyPropertyChanged("minScore");
}
int PhSegmentNode::getMinPixels() const { return _impl->minPixels; }
void PhSegmentNode::setMinPixels(int pixels) {
  pixels = std::max(pixels, 1);
  if (_impl->minPixels == pixels)
    return;
  _impl->minPixels = pixels;
  notifyPropertyChanged("minPixels");
}
const std::string &PhSegmentNode::getClasses() const { return _impl->classes; }
void PhSegmentNode::setClasses(const std::string &classes) {
  if (_impl->classes == classes)
    return;
  _impl->classes = classes;
  notifyPropertyChanged("classes");
}
int PhSegmentNode::getInputSize() const { return _impl->inputSize; }
void PhSegmentNode::setInputSize(int size) {
  size = std::max(size, 0);
  if (_impl->inputSize == size)
    return;
  _impl->inputSize = size;
  notifyPropertyChanged("inputSize");
}

bool PhSegmentNode::prepareJob() {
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
  _impl->jobMinPixels = _impl->minPixels;
  _impl->jobClasses = classList(_impl->classes);
  _impl->jobInputSize = _impl->inputSize;
  return true;
}

void PhSegmentNode::runJob() {
  Impl &d = *_impl;
  d.found = nullptr;
  d.labels = d.mask = d.shown = nullptr;
  d.count = 0;
  d.error.clear();
  const std::string path = d.jobModel ? d.jobModel->path() : std::string();
  if (path.empty()) {
    d.error = "Choose a segmentation model (.onnx: Mask R-CNN, LRASPP, "
              "DeepLabV3, SegFormer).";
    return;
  }
  if (const uint64_t version = d.jobModel->getVersion();
      path != d.loadedPath || version != d.loadedVersion) {
    d.loadedPath = path;
    d.loadedVersion = version;
    auto session = d.jobModel->openWorkerSession();
    d.segmenter =
        session ? std::make_unique<PhSegmenter>(std::move(session)) : nullptr;
  }
  if (!d.segmenter) {
    d.error = "The model does not load (an ML backend such as ONNX Runtime "
              "may be off).";
    return;
  }
  if (!d.segmenter->isValid()) {
    d.error = d.segmenter->problem();
    return;
  }
  d.segmenter->setClassNames(d.jobModel->classNameList());
  d.segmenter->setInputSize(d.jobInputSize);

  const auto began = std::chrono::steady_clock::now();
  PhSegmentation segmentation = d.segmenter->segment(
      *d.picture, d.jobMinScore, static_cast<uint32_t>(d.jobMinPixels));
  d.names = d.segmenter->classNames();
  phKeepClasses(segmentation, d.jobClasses, d.names);
  d.milliseconds = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - began)
                       .count();

  std::vector<float> rows;
  rows.reserve(segmentation.segments.size() * kColumns);
  for (const PhSegment &s : segmentation.segments)
    rows.insert(rows.end(), {s.x, s.y, s.width, s.height, s.score,
                             static_cast<float>(s.label)});
  d.count = static_cast<int>(segmentation.segments.size());
  if (d.count)
    d.found = PhTensor::fromFloats({static_cast<int64_t>(d.count), kColumns},
                                   rows.data());
  d.labels = phSegmentLabels(segmentation);
  if (d.labels) {
    d.mask = std::make_shared<PhImage>(d.labels->width(), d.labels->height(),
                                       PhPixelFormat::R8);
    std::transform(d.labels->data(), d.labels->data() + segmentation.at.size(),
                   d.mask->data(),
                   [](uint8_t label) -> uint8_t { return label ? 255 : 0; });
  }
  d.shown = phPaintSegments(*d.picture, segmentation, d.names);
}

void PhSegmentNode::publishResult() {
  const auto image = [](const std::shared_ptr<PhImage> &picture) {
    return picture ? PhVariant(picture) : PhVariant();
  };
  findOutput("segments")
      ->setValue(_impl->found ? PhVariant(_impl->found) : PhVariant());
  findOutput("count")->setValue(static_cast<double>(_impl->count));
  findOutput("labels")->setValue(image(_impl->labels));
  findOutput("mask")->setValue(image(_impl->mask));
  findOutput("image")->setValue(image(_impl->shown));
  findOutput("names")->setValue(phJoinClassNames(_impl->names));
  findOutput("milliseconds")->setValue(_impl->milliseconds);
  findOutput("error")->setValue(_impl->error);
  if (_impl->error.empty())
    trigger("done");
}

void PhSegmentNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
}

PH_REGISTRATION {
  PhType<PhSegmentNode>("SegmentNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Segment"))
      .property("model", &PhSegmentNode::getModel, &PhSegmentNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The segmentation model (.onnx): an instance one as torchvision "
            "exports Mask R-CNN, or a semantic one (LRASPP, DeepLabV3, "
            "SegFormer) giving each class's score at each place.")
      .property("minScore", &PhSegmentNode::getMinScore,
                &PhSegmentNode::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Less sure than this is left out: an instance's score, a "
            "semantic piece's mean probability.")
      .property("minPixels", &PhSegmentNode::getMinPixels,
                &PhSegmentNode::setMinPixels)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "A semantic model's piece smaller than this many pixels is left "
            "out.")
      .property("classes", &PhSegmentNode::getClasses,
                &PhSegmentNode::setClasses)
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"person, chair\"); "
            "empty keeps all.")
      .property("inputSize", &PhSegmentNode::getInputSize,
                &PhSegmentNode::setInputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "For a semantic model with its picture's size left free: the "
            "picture's longer side as it is given (0: 640). Smaller is "
            "faster and coarser.");
}
