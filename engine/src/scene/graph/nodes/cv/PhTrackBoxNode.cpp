#include "scene/graph/nodes/cv/PhTrackBoxNode.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhBoxTracking.hpp"
#include "cv/PhBoxTrackingServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"
#include "resource/cv/PhOpticalFlowResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>

namespace {

PhBoxTrackingServer *boxServer() {
  return PhEngine::getInstance().findSubsystem<PhBoxTrackingServer>();
}

std::optional<PhBoxMethod> methodOf(const std::string &name) {
  auto *server = boxServer();
  if (!server)
    return std::nullopt;
  return server->findMethod(name.empty() ? server->defaultMethod() : name);
}

// What a step is made of: another of these is another step.
struct StepKey {
  std::string method;
  std::vector<std::string> modelFiles;
  bool operator==(const StepKey &) const = default;
};

bool pulsed(PhGraphPort *port, uint64_t &kept) {
  if (!port)
    return false;
  const uint64_t now = port->revision();
  const bool arrived = now != kept;
  kept = now;
  return arrived;
}

} // namespace

struct PhTrackBoxNode::Impl {
  std::string method;
  PhRef<PhResource> model, secondModel, thirdModel;
  float minScore = 0.3f;
  int row = 0;
  bool autoStart = true;
  uint64_t startRevision = 0, stopRevision = 0, boxRevision = 0;
  // Asked for before there was a picture (or a box) to do it with.
  bool startPending = false, stopPending = false;
  // Whether the job's follower follows something: kept on the graph side.
  bool following = false;

  // The job's.
  StepKey jobKey;
  float jobMinScore = 0.3f;
  std::optional<PhRectf> jobStart;
  bool jobStop = false;
  std::optional<StepKey> made;
  std::unique_ptr<PhBoxFollower> follower;
  std::shared_ptr<const PhImage> picture;
  const PhImage *lastPicture = nullptr;
  bool wasFound = false;
  bool startedNow = false, lostNow = false;
  std::shared_ptr<PhTensor> box;
  std::shared_ptr<PhImage> shown;
  std::string error;
};

PhTrackBoxNode::PhTrackBoxNode() : _impl(std::make_unique<Impl>()) {
  setName("Track Box");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addInput("box", "tensor");
  addExecInput("start");
  addExecInput("stop");
  addOutput("box", "tensor");
  addOutput("found", "bool");
  addOutput("score", "number");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("started");
  addExecOutput("lost");
  addExecOutput("done");
}

PhTrackBoxNode::~PhTrackBoxNode() = default;

std::string PhTrackBoxNode::getMethod() const { return _impl->method; }
void PhTrackBoxNode::setMethod(const std::string &method) {
  if (_impl->method == method)
    return;
  _impl->method = method;
  notifyPropertyChanged("method");
}

#define PH_TRACK_BOX_SETTING(Type, Getter, Setter, member, name, ...)          \
  Type PhTrackBoxNode::Getter() const { return _impl->member; }                \
  void PhTrackBoxNode::Setter(Type value) {                                    \
    __VA_ARGS__;                                                               \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_TRACK_BOX_SETTING(float, getMinScore, setMinScore, minScore, "minScore",
                     value = std::clamp(value, 0.0f, 1.0f))
PH_TRACK_BOX_SETTING(int, getRow, setRow, row, "row",
                     value = std::max(0, value))
PH_TRACK_BOX_SETTING(bool, getAutoStart, setAutoStart, autoStart, "autoStart", )
#undef PH_TRACK_BOX_SETTING

PhRef<PhResource> PhTrackBoxNode::getModel() const { return _impl->model; }
void PhTrackBoxNode::setModel(PhRef<PhResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
PhRef<PhResource> PhTrackBoxNode::getSecondModel() const {
  return _impl->secondModel;
}
void PhTrackBoxNode::setSecondModel(PhRef<PhResource> model) {
  if (_impl->secondModel.shared() == model.shared())
    return;
  _impl->secondModel = std::move(model);
  notifyPropertyChanged("secondModel");
}

PhRef<PhResource> PhTrackBoxNode::getThirdModel() const {
  return _impl->thirdModel;
}
void PhTrackBoxNode::setThirdModel(PhRef<PhResource> model) {
  if (_impl->thirdModel.shared() == model.shared())
    return;
  _impl->thirdModel = std::move(model);
  notifyPropertyChanged("thirdModel");
}

bool PhTrackBoxNode::methodNeedsModel() const {
  const auto method = methodOf(_impl->method);
  return method && !method->models.empty();
}
bool PhTrackBoxNode::methodNeedsSecondModel() const {
  const auto method = methodOf(_impl->method);
  return method && method->models.size() >= 2;
}
bool PhTrackBoxNode::methodNeedsThirdModel() const {
  const auto method = methodOf(_impl->method);
  return method && method->models.size() >= 3;
}
bool PhTrackBoxNode::methodScores() const {
  const auto method = methodOf(_impl->method);
  return method && method->scores;
}

std::string PhTrackBoxNode::methodChoices() const {
  auto *server = boxServer();
  const std::string fallback = server ? server->defaultMethod() : "";
  std::string choices =
      "\tDefault" + (fallback.empty() ? std::string() : " (" + fallback + ")");
  if (server)
    for (const std::string &name : server->getMethodNames())
      choices += "\n" + name + "\t" + name;
  return choices;
}

std::string PhTrackBoxNode::modelChoices() const {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  const auto method = methodOf(_impl->method);
  std::string choices = "\tNone";
  if (!assets || !method || method->modelType.empty())
    return choices;
  for (const std::string &path : assets->assetPathsOfType(method->modelType))
    if (const PhAsset *asset = assets->getByPath(path))
      choices +=
          "\n" + asset->id + "\t" + std::filesystem::path(path).stem().string();
  return choices;
}

bool PhTrackBoxNode::prepareJob() {
  if (pulsed(findInput("start"), _impl->startRevision)) {
    _impl->startPending = true;
    _impl->stopPending = false;
  }
  if (pulsed(findInput("stop"), _impl->stopRevision)) {
    _impl->stopPending = true;
    _impl->startPending = false;
  }
  auto *boxPort = findInput("box");
  const bool newBox = boxPort && pulsed(boxPort, _impl->boxRevision);

  // The box to start from, when one is asked for.
  std::optional<PhRectf> start;
  if (_impl->startPending ||
      (_impl->autoStart && !_impl->following && !_impl->stopPending && newBox))
    if (auto rows = boxPort->value().getAs<PhTensor>();
        rows && rows->floatData() && rows->rank() == 2 && rows->dim(1) >= 4 &&
        rows->dim(0) > _impl->row) {
      const float *r = rows->floatData() + _impl->row * rows->dim(1);
      start = PhRectf(r[0], r[1], r[2], r[3]);
    }

  auto picture = findInput("image")->value().getAs<PhImage>();
  if (!picture)
    return false;
  if (!start && !_impl->stopPending && picture.get() == _impl->lastPicture)
    return false;
  _impl->lastPicture = picture.get();
  _impl->picture = std::move(picture);
  _impl->jobStart = start;
  _impl->jobStop = _impl->stopPending;
  _impl->stopPending = false;
  if (start) {
    _impl->startPending = false;
    _impl->following = true;
  }
  if (_impl->jobStop)
    _impl->following = false;

  auto *server = boxServer();
  _impl->jobKey.method =
      _impl->method.empty() && server ? server->defaultMethod() : _impl->method;
  _impl->jobKey.modelFiles = {
      PhOpticalFlowResource::modelFileOf(_impl->model.get()),
      PhOpticalFlowResource::modelFileOf(_impl->secondModel.get()),
      PhOpticalFlowResource::modelFileOf(_impl->thirdModel.get())};
  _impl->jobMinScore = _impl->minScore;
  return true;
}

void PhTrackBoxNode::runJob() {
  _impl->error.clear();
  _impl->startedNow = _impl->lostNow = false;
  if (_impl->jobStop) {
    _impl->follower.reset();
    _impl->made.reset();
    _impl->wasFound = false;
  }
  if (_impl->jobStart && (!_impl->made || *_impl->made != _impl->jobKey)) {
    _impl->made = _impl->jobKey;
    _impl->follower.reset();
    if (_impl->jobKey.method.empty())
      _impl->error = "No way of following a box needs no model: enable the "
                     "OpenCV plugin.";
    else if (auto *server = boxServer())
      if (auto step = server->createStep(
              _impl->jobKey.method, _impl->jobKey.modelFiles, _impl->error))
        _impl->follower = std::make_unique<PhBoxFollower>(std::move(step));
    if (!_impl->follower)
      _impl->made.reset();
  }
  if (_impl->follower) {
    _impl->follower->setMinScore(_impl->jobMinScore);
    if (_impl->jobStart) {
      if (_impl->follower->start(_impl->picture, *_impl->jobStart,
                                 _impl->error)) {
        _impl->startedNow = true;
        _impl->wasFound = true;
      }
    } else if (_impl->follower->started() &&
               _impl->follower->follow(_impl->picture, _impl->error)) {
      _impl->lostNow = _impl->wasFound && !_impl->follower->found();
      _impl->wasFound = _impl->follower->found();
    }
  }

  const bool following = _impl->follower && _impl->follower->started();
  _impl->box = nullptr;
  if (following) {
    const PhRectf &b = _impl->follower->box();
    const float row[] = {b.x(), b.y(), b.width(), b.height(),
                         _impl->follower->score()};
    _impl->box = PhTensor::fromFloats({1, 5}, row);
  }
  _impl->shown = PhImageOps::convert(*_impl->picture, PhPixelFormat::RGBA8);
  if (_impl->shown && following) {
    const PhImagePainter paint{_impl->shown->data(), _impl->shown->width(),
                               _impl->shown->height()};
    const PhRectf &b = _impl->follower->box();
    const PhImagePainter::Colour colour =
        _impl->follower->found() ? PhImagePainter::Colour{40, 255, 80}
                                 : PhImagePainter::Colour{255, 60, 40};
    const float x0 = b.x(), y0 = b.y(), x1 = b.x() + b.width(),
                y1 = b.y() + b.height();
    paint.line(x0, y0, x1, y0, 2, colour);
    paint.line(x1, y0, x1, y1, 2, colour);
    paint.line(x1, y1, x0, y1, 2, colour);
    paint.line(x0, y1, x0, y0, 2, colour);
  }
}

void PhTrackBoxNode::publishResult() {
  const bool following = _impl->follower && _impl->follower->started();
  _impl->following = following;
  const bool found = following && _impl->follower->found();
  findOutput("box")->setValue(_impl->box ? PhVariant(_impl->box) : PhVariant());
  findOutput("found")->setValue(found);
  findOutput("score")->setValue(
      following ? static_cast<double>(_impl->follower->score()) : -1.0);
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  findOutput("error")->setValue(_impl->error);
  if (_impl->startedNow)
    trigger("started");
  if (_impl->lostNow)
    trigger("lost");
  if (_impl->error.empty())
    trigger("done");
}

void PhTrackBoxNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
  _impl->following = false;
  _impl->startPending = _impl->stopPending = false;
  _impl->wasFound = false;
  _impl->follower.reset();
  _impl->made.reset();
  for (const auto &[name, kept] : {std::pair{"start", &_impl->startRevision},
                                   std::pair{"stop", &_impl->stopRevision},
                                   std::pair{"box", &_impl->boxRevision}})
    if (auto *port = findInput(name))
      *kept = port->revision();
}

PH_REGISTRATION {
  PhType<PhTrackBoxNode>("TrackBoxNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Track Box"))
      .method("methodChoices", &PhTrackBoxNode::methodChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhTrackBoxNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "method", [](const PhTrackBoxNode &n) { return n.getMethod(); },
          [](PhTrackBoxNode &n, const std::string &v) { n.setMethod(v); })
      .meta(PhMeta::ProviderKind, "boxTracking")
      .meta("options_method", "methodChoices")
      .meta(PhMeta::Description,
            "How the box is followed: OpenCV CSRT (sure, slower), OpenCV KCF "
            "(quick), OpenCV MOSSE (quickest), OpenCV MedianFlow (says lost "
            "well), OpenCV TLD (finds it again), OpenCV MIL, OpenCV Boosting, "
            "or a network -- OpenCV ViT (one model, "
            "object_tracking_vittrack_*.onnx), OpenCV Nano (two: "
            "nanotrack_backbone and nanotrack_head) or OpenCV DaSiamRPN "
            "(three). Default: the first that needs no model.")
      .readonly_property("methodNeedsModel", &PhTrackBoxNode::methodNeedsModel)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("methodNeedsSecondModel",
                         &PhTrackBoxNode::methodNeedsSecondModel)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("methodNeedsThirdModel",
                         &PhTrackBoxNode::methodNeedsThirdModel)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("methodScores", &PhTrackBoxNode::methodScores)
      .meta(PhMeta::EditorVisible, false)
      .property("model", &PhTrackBoxNode::getModel, &PhTrackBoxNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description,
            "The network (.onnx): ViT's model, Nano's backbone, or "
            "DaSiamRPN's model.")
      .property("secondModel", &PhTrackBoxNode::getSecondModel,
                &PhTrackBoxNode::setSecondModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsSecondModel")
      .meta(PhMeta::Description,
            "Nano's head (nanotrack_head_*.onnx), or DaSiamRPN's "
            "kernel_cls1.")
      .property("thirdModel", &PhTrackBoxNode::getThirdModel,
                &PhTrackBoxNode::setThirdModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsThirdModel")
      .meta(PhMeta::Description, "DaSiamRPN's kernel_r1.")
      .property("minScore", &PhTrackBoxNode::getMinScore,
                &PhTrackBoxNode::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "methodScores")
      .meta(PhMeta::Description,
            "A network less sure than this has lost the thing.")
      .property("row", &PhTrackBoxNode::getRow, &PhTrackBoxNode::setRow)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which row of `box` to start from: 0 is the first (the most "
            "certain person or face).")
      .property("autoStart", &PhTrackBoxNode::getAutoStart,
                &PhTrackBoxNode::setAutoStart)
      .meta(PhMeta::Description,
            "Start from a new box by itself while nothing is followed (after "
            "`stop`, or before the first start). Lost is still following: "
            "the way may find it again.");
}
