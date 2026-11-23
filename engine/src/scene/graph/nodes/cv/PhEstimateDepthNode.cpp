#include "scene/graph/nodes/cv/PhEstimateDepthNode.hpp"

#include "core/PhImage.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

struct PhEstimateDepthNode::Impl {
  PhRef<PhModelResource> model;
  PhMonoDepthValues values = PhMonoDepthValues::Relative;
  int inputSize = 0;
  float near = 0.5f, far = 5.0f;
  float trainedFieldOfView = 0.0f, fieldOfView = 60.0f;

  // The job's.
  std::shared_ptr<PhModelResource> jobModel;
  PhMonoDepthValues jobValues = PhMonoDepthValues::Relative;
  int jobInputSize = 0;
  float jobNear = 0.5f, jobFar = 5.0f;
  float jobTrained = 0.0f, jobFieldOfView = 60.0f;
  std::string loadedPath;
  // The model's version the estimator was opened at: an edit (its device, its
  // backend) or a reload opens it again. Only then -- a model that does not
  // load is tried once, not for every picture.
  uint64_t loadedVersion = 0;
  std::unique_ptr<PhMonoDepth> estimator;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;

  std::shared_ptr<const PhImage> depth, shown;
  double milliseconds = 0.0;
  std::string error;
};

PhEstimateDepthNode::PhEstimateDepthNode() : _impl(std::make_unique<Impl>()) {
  setName("Estimate Depth");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("depth", "image");
  addOutput("image", "image");
  addOutput("milliseconds", "number");
  addOutput("error", "string");
  addExecOutput("done");
}

PhEstimateDepthNode::~PhEstimateDepthNode() = default;

PhRef<PhModelResource> PhEstimateDepthNode::getModel() const {
  return _impl->model;
}
void PhEstimateDepthNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}

#define PH_ESTIMATE_FIELD(Type, Getter, Setter, member, name, limit)           \
  Type PhEstimateDepthNode::Getter() const { return _impl->member; }           \
  void PhEstimateDepthNode::Setter(Type value) {                               \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_ESTIMATE_FIELD(PhMonoDepthValues, getValues, setValues, values, "values",
                  value)
PH_ESTIMATE_FIELD(int, getInputSize, setInputSize, inputSize, "inputSize",
                  std::clamp(value, 0, 2048))
PH_ESTIMATE_FIELD(float, getNear, setNear, near, "near", std::max(value, 0.01f))
PH_ESTIMATE_FIELD(float, getFar, setFar, far, "far", std::max(value, 0.02f))
PH_ESTIMATE_FIELD(float, getTrainedFieldOfView, setTrainedFieldOfView,
                  trainedFieldOfView, "trainedFieldOfView",
                  std::clamp(value, 0.0f, 179.0f))
PH_ESTIMATE_FIELD(float, getFieldOfView, setFieldOfView, fieldOfView,
                  "fieldOfView", std::clamp(value, 1.0f, 179.0f))
#undef PH_ESTIMATE_FIELD

bool PhEstimateDepthNode::prepareJob() {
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
  _impl->jobValues = _impl->values;
  _impl->jobInputSize = _impl->inputSize;
  _impl->jobNear = _impl->near;
  _impl->jobFar = _impl->far;
  _impl->jobTrained = _impl->trainedFieldOfView;
  _impl->jobFieldOfView = _impl->fieldOfView;
  return true;
}

void PhEstimateDepthNode::runJob() {
  Impl &d = *_impl;
  d.depth = d.shown = nullptr;
  d.error.clear();
  const std::string path = d.jobModel ? d.jobModel->path() : std::string();
  if (path.empty()) {
    d.error = "Choose a depth model (.onnx: Depth Anything V2).";
    return;
  }
  if (const uint64_t version = d.jobModel->getVersion();
      path != d.loadedPath || version != d.loadedVersion) {
    d.loadedPath = path;
    d.loadedVersion = version;
    auto session = d.jobModel->openWorkerSession();
    d.estimator =
        session ? std::make_unique<PhMonoDepth>(std::move(session)) : nullptr;
  }
  if (!d.estimator) {
    d.error = "The model does not load (an ML backend such as ONNX Runtime "
              "may be off).";
    return;
  }
  if (!d.estimator->isValid()) {
    d.error = d.estimator->problem();
    return;
  }
  const auto began = std::chrono::steady_clock::now();
  d.estimator->setInputSize(d.jobInputSize);
  auto raw = d.estimator->estimate(*d.picture);
  d.milliseconds = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - began)
                       .count();
  if (!raw) {
    d.error = "The model gave nothing.";
    return;
  }
  if (d.jobValues == PhMonoDepthValues::Metres && d.jobTrained > 0.0f) {
    // The picture's lens, as wide across as said.
    const float across = d.jobFieldOfView * std::numbers::pi_v<float> / 180.0f;
    PhCameraIntrinsics lens;
    lens.width = raw->width();
    lens.height = raw->height();
    lens.fx = lens.fy = 0.5f * raw->width() / std::tan(0.5f * across);
    lens.cx = 0.5f * raw->width() - 0.5f;
    lens.cy = 0.5f * raw->height() - 0.5f;
    phDepthForLens(*raw, lens, d.jobTrained);
  }
  d.depth = d.jobValues == PhMonoDepthValues::Metres
                ? std::shared_ptr<const PhImage>(raw)
                : phDepthFromRelative(*raw, d.jobNear, d.jobFar);
  if (d.depth)
    d.shown = PhDepthOps::colorizeDepth(
        *d.depth, d.jobValues == PhMonoDepthValues::Metres ? 0.0f : d.jobNear,
        d.jobValues == PhMonoDepthValues::Metres ? 0.0f : d.jobFar);
}

void PhEstimateDepthNode::publishResult() {
  const auto image = [](const std::shared_ptr<const PhImage> &picture) {
    return picture ? PhVariant(std::const_pointer_cast<PhImage>(picture))
                   : PhVariant();
  };
  findOutput("depth")->setValue(image(_impl->depth));
  findOutput("image")->setValue(image(_impl->shown));
  findOutput("milliseconds")->setValue(_impl->milliseconds);
  findOutput("error")->setValue(_impl->error);
  if (_impl->error.empty())
    trigger("done");
}

void PhEstimateDepthNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
}

PH_REGISTRATION {
  PhType<PhEstimateDepthNode>("EstimateDepthNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Estimate Depth"))
      .property("model", &PhEstimateDepthNode::getModel,
                &PhEstimateDepthNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The depth model (.onnx): Depth Anything V2, relative or metric, "
            "as Hugging Face exports it.")
      .property("values", &PhEstimateDepthNode::getValues,
                &PhEstimateDepthNode::setValues)
      .meta(PhMeta::Description,
            "What the model gives. Relative: nearer and farther only, spread "
            "from Near to Far. Metres: depth as it is.")
      .property("inputSize", &PhEstimateDepthNode::getInputSize,
                &PhEstimateDepthNode::setInputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2048)
      .meta(PhMeta::Description,
            "The side the picture is fitted to for a model of a free size "
            "(0: 518). Larger is finer and slower.")
      .property("near", &PhEstimateDepthNode::getNear,
                &PhEstimateDepthNode::setNear)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Relative: where the nearest of the picture is put, metres.")
      .property("far", &PhEstimateDepthNode::getFar,
                &PhEstimateDepthNode::setFar)
      .meta(PhMeta::Min, 0.02f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Relative: where the farthest of the picture is put, metres.")
      .property("trainedFieldOfView",
                &PhEstimateDepthNode::getTrainedFieldOfView,
                &PhEstimateDepthNode::setTrainedFieldOfView)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Metres: how many degrees across the model's training pictures "
            "saw (about 60 for the indoor models), to scale its depth for "
            "this picture's lens. 0 takes the depth as it is.")
      .property("fieldOfView", &PhEstimateDepthNode::getFieldOfView,
                &PhEstimateDepthNode::setFieldOfView)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How many degrees across the picture saw, for Trained Field Of "
            "View.");
}
