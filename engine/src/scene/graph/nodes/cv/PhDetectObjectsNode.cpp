#include "scene/graph/nodes/cv/PhDetectObjectsNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhString.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhObjectDetection.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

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
      {255, 64, 64},  {64, 220, 64}, {64, 128, 255}, {255, 200, 0},
      {255, 64, 255}, {0, 220, 220}, {255, 140, 0},  {160, 90, 255}};
  return kColours[static_cast<size_t>(label) % std::size(kColours)];
}

} // namespace

// One model and the detector open on it.
struct Slot {
  std::string loadedPath;
  // The model's version the session was opened at: an edit (its device, its
  // backend) or a reload bumps it, and the session is opened again. Only
  // then -- a model that does not load is tried once, not for every picture.
  uint64_t loadedVersion = 0;
  std::unique_ptr<PhObjectDetector> detector;

  // Empty when it is ready, or when there is no model and none is needed.
  std::string load(const std::shared_ptr<PhModelResource> &model) {
    const std::string path = model ? model->path() : std::string();
    const uint64_t version = model ? model->getVersion() : 0;
    if (path != loadedPath || version != loadedVersion) {
      loadedPath = path;
      loadedVersion = version;
      detector.reset();
      if (!path.empty())
        if (auto session = model->openWorkerSession())
          detector = std::make_unique<PhObjectDetector>(std::move(session));
    }
    if (path.empty())
      return {};
    if (!detector)
      return "The model does not load (an ML backend such as ONNX Runtime "
             "may be off).";
    if (!detector->isValid())
      return detector->problem();
    return {};
  }
};

struct PhDetectObjectsNode::Impl {
  PhRef<PhModelResource> model;
  PhRef<PhModelResource> extraModel;
  PhDetectionPlan plan;
  std::string classes;
  int inputSize = 0;
  bool imageNet = false;
  PhDetectorResize resize = PhDetectorResize::Native;

  // The job's.
  std::shared_ptr<PhModelResource> jobModel, jobExtraModel;
  PhDetectionPlan jobPlan;
  int jobInputSize = 0;
  bool jobImageNet = false;
  PhDetectorResize jobResize = PhDetectorResize::Native;
  Slot main, extra;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::shared_ptr<PhTensor> found;
  int count = 0;
  double milliseconds = 0.0;
  std::shared_ptr<PhImage> shown;
  std::string error;
  // The classes' names the detector used (PhClassNames); empty for COCO's.
  std::vector<std::string> names;
};

PhDetectObjectsNode::PhDetectObjectsNode() : _impl(std::make_unique<Impl>()) {
  setName("Detect Objects");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("detections", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("names", "string");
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
PhRef<PhModelResource> PhDetectObjectsNode::getExtraModel() const {
  return _impl->extraModel;
}
void PhDetectObjectsNode::setExtraModel(PhRef<PhModelResource> model) {
  if (_impl->extraModel.shared() == model.shared())
    return;
  _impl->extraModel = std::move(model);
  notifyPropertyChanged("extraModel");
}

#define PH_DETECT_FIELD(Type, Getter, Setter, member, name, limit)             \
  Type PhDetectObjectsNode::Getter() const { return _impl->member; }           \
  void PhDetectObjectsNode::Setter(Type value) {                               \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_DETECT_FIELD(float, getMinScore, setMinScore, plan.minScore, "minScore",
                std::clamp(value, 0.0f, 1.0f))
PH_DETECT_FIELD(float, getOverlap, setOverlap, plan.overlap, "overlap",
                std::clamp(value, 0.0f, 1.0f))
PH_DETECT_FIELD(PhDetectorResize, getResize, setResize, resize, "resize", value)
PH_DETECT_FIELD(PhDetectionMerge, getMerge, setMerge, plan.merge, "merge",
                value)
PH_DETECT_FIELD(float, getSoftSigma, setSoftSigma, plan.softSigma, "softSigma",
                std::max(value, 0.01f))
PH_DETECT_FIELD(bool, getFlip, setFlip, plan.flip, "flip", value)
PH_DETECT_FIELD(PhVector2f, getFocusMin, setFocusMin, plan.focusMin, "focusMin",
                value)
PH_DETECT_FIELD(PhVector2f, getFocusMax, setFocusMax, plan.focusMax, "focusMax",
                value)
PH_DETECT_FIELD(bool, getFocusOnly, setFocusOnly, plan.focusOnly, "focusOnly",
                value)
#undef PH_DETECT_FIELD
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
  _impl->jobExtraModel = _impl->extraModel.shared();
  _impl->jobPlan = _impl->plan;
  _impl->jobPlan.classes = classList(_impl->classes);
  _impl->jobInputSize = _impl->inputSize;
  _impl->jobImageNet = _impl->imageNet;
  _impl->jobResize = _impl->resize;
  return true;
}

void PhDetectObjectsNode::runJob() {
  _impl->found = nullptr;
  _impl->shown = nullptr;
  _impl->count = 0;
  _impl->error.clear();
  if (!_impl->jobModel || _impl->jobModel->path().empty()) {
    _impl->error = "Choose a detector model (.onnx: YOLOX or RT-DETR).";
    return;
  }
  if (_impl->error = _impl->main.load(_impl->jobModel); !_impl->error.empty())
    return;
  if (_impl->error = _impl->extra.load(_impl->jobExtraModel);
      !_impl->error.empty()) {
    _impl->error = "The extra model: " + _impl->error;
    return;
  }
  // The model asset's class names (written there, or in a file beside it);
  // none leaves them to the model's metadata, or COCO's.
  const std::vector<std::string> names = _impl->jobModel->classNameList();
  std::vector<PhObjectDetector *> detectors;
  for (Slot *slot : {&_impl->main, &_impl->extra})
    if (slot->detector) {
      slot->detector->setClassNames(names);
      slot->detector->setFreeInputSize(_impl->jobInputSize);
      slot->detector->setImageNetValues(_impl->jobImageNet);
      slot->detector->setResize(_impl->jobResize);
      detectors.push_back(slot->detector.get());
    }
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
  const std::vector<PhDetection> kept =
      phDetect(detectors, *picture, _impl->jobPlan);
  _impl->names = _impl->main.detector->classNames();
  _impl->milliseconds = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - began)
                            .count();

  const int w = picture->width(), h = picture->height();
  std::vector<float> rows;
  rows.reserve(kept.size() * kColumns);
  _impl->shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
  // The part looked at again, as a frame.
  if (const PhDetectionPlan &p = _impl->jobPlan;
      _impl->shown && p.focusMin != p.focusMax) {
    const PhImagePainter paint{_impl->shown->data(), w, h};
    const float x0 =
        std::clamp(std::min(p.focusMin.x(), p.focusMax.x()), 0.0f, 1.0f) *
        (w - 1);
    const float y0 =
        std::clamp(std::min(p.focusMin.y(), p.focusMax.y()), 0.0f, 1.0f) *
        (h - 1);
    const float x1 =
        std::clamp(std::max(p.focusMin.x(), p.focusMax.x()), 0.0f, 1.0f) *
        (w - 1);
    const float y1 =
        std::clamp(std::max(p.focusMin.y(), p.focusMax.y()), 0.0f, 1.0f) *
        (h - 1);
    const PhImagePainter::Colour grey{160, 160, 160};
    paint.line(x0, y0, x1, y0, 1, grey);
    paint.line(x1, y0, x1, y1, 1, grey);
    paint.line(x1, y1, x0, y1, 1, grey);
    paint.line(x0, y1, x0, y0, 1, grey);
  }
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
  findOutput("names")->setValue(phJoinClassNames(_impl->names));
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
  PhEnum<PhDetectorResize>("DetectorResize")
      .module("SceneGraph")
      .value("Native", PhDetectorResize::Native)
      .value("Letterbox", PhDetectorResize::Letterbox)
      .value("Stretch", PhDetectorResize::Stretch);
  PhEnum<PhDetectionMerge>("DetectionMerge")
      .module("SceneGraph")
      .value("NMS", PhDetectionMerge::Nms)
      .value("Soft-NMS", PhDetectionMerge::SoftNms)
      .value("WBF", PhDetectionMerge::Wbf);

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
      .property("extraModel", &PhDetectObjectsNode::getExtraModel,
                &PhDetectObjectsNode::setExtraModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A second detector on the same pictures, its boxes merged with "
            "the first's: an ensemble (WBF is the merge for it). Empty for "
            "none.")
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
            "over its deviation, not 0..1.")
      .property("resize", &PhDetectObjectsNode::getResize,
                &PhDetectObjectsNode::setResize)
      .meta(PhMeta::Description,
            "How the picture is fitted to the model. Native: as it was "
            "trained (YOLOX letterboxed, a DETR stretched). Letterbox: its "
            "aspect kept, the rest grey. Stretch: the aspect not kept.")
      .property("merge", &PhDetectObjectsNode::getMerge,
                &PhDetectObjectsNode::setMerge)
      .meta(PhMeta::Description,
            "How overlapping boxes become one, whatever class each says. "
            "NMS: the surest. Soft-NMS: the others kept, less sure the more "
            "they overlap it. WBF: averaged, surer the more looks (models, "
            "mirror, focus) agree.")
      .property("softSigma", &PhDetectObjectsNode::getSoftSigma,
                &PhDetectObjectsNode::setSoftSigma)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Soft-NMS: how gently overlap lowers a score (larger is "
            "gentler).")
      .property("flip", &PhDetectObjectsNode::getFlip,
                &PhDetectObjectsNode::setFlip)
      .meta(PhMeta::Description,
            "Also look at the picture mirrored left to right, and merge: "
            "twice the time.")
      .property("focusMin", &PhDetectObjectsNode::getFocusMin,
                &PhDetectObjectsNode::setFocusMin)
      .meta(PhMeta::Description,
            "A part of the picture looked at again on its own, filling the "
            "model's input -- far things are larger there: its top-left "
            "corner, as fractions of the picture. The same as Focus Max for "
            "none.")
      .property("focusMax", &PhDetectObjectsNode::getFocusMax,
                &PhDetectObjectsNode::setFocusMax)
      .meta(PhMeta::Description,
            "The part's bottom-right corner, as fractions of the picture.")
      .property("focusOnly", &PhDetectObjectsNode::getFocusOnly,
                &PhDetectObjectsNode::setFocusOnly)
      .meta(PhMeta::Description,
            "Look at the part only, not the whole picture.");
}
