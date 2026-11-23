#include "scene/graph/nodes/cv/PhDetectPeopleNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhPoseEstimation.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// What a detector of any input size is given: rtmlib's tiny one is 416.
constexpr int kDefaultInput = 416;

} // namespace

struct PhDetectPeopleNode::Impl {
  PhRef<PhModelResource> model;
  float threshold = 0.5f;
  int maxPeople = 0;

  // The job's.
  std::shared_ptr<PhModelResource> jobModel;
  float jobThreshold = 0.5f;
  int jobMaxPeople = 0;
  std::string loadedPath;
  // The model's version the session was opened at: an edit (its device, its
  // backend) or a reload opens it again. Only then -- a model that does not
  // load is tried once, not for every picture.
  uint64_t loadedVersion = 0;
  std::unique_ptr<PhMlSession> session;
  int inputSize = kDefaultInput;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::shared_ptr<PhTensor> people;
  int count = 0;
  std::shared_ptr<PhImage> mask;
  std::shared_ptr<PhImage> shown;
  std::string error;
};

PhDetectPeopleNode::PhDetectPeopleNode() : _impl(std::make_unique<Impl>()) {
  setName("Detect People");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("people", "tensor");
  addOutput("count", "number");
  addOutput("mask", "image");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhDetectPeopleNode::~PhDetectPeopleNode() = default;

PhRef<PhModelResource> PhDetectPeopleNode::getModel() const {
  return _impl->model;
}
void PhDetectPeopleNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
float PhDetectPeopleNode::getThreshold() const { return _impl->threshold; }
void PhDetectPeopleNode::setThreshold(float score) {
  score = std::clamp(score, 0.0f, 1.0f);
  if (_impl->threshold == score)
    return;
  _impl->threshold = score;
  notifyPropertyChanged("threshold");
}
int PhDetectPeopleNode::getMaxPeople() const { return _impl->maxPeople; }
void PhDetectPeopleNode::setMaxPeople(int count) {
  count = std::max(0, count);
  if (_impl->maxPeople == count)
    return;
  _impl->maxPeople = count;
  notifyPropertyChanged("maxPeople");
}

bool PhDetectPeopleNode::prepareJob() {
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
  _impl->jobThreshold = _impl->threshold;
  _impl->jobMaxPeople = _impl->maxPeople;
  return true;
}

void PhDetectPeopleNode::runJob() {
  _impl->people = nullptr;
  _impl->mask = nullptr;
  _impl->shown = nullptr;
  _impl->count = 0;
  _impl->error.clear();
  const std::string path =
      _impl->jobModel ? _impl->jobModel->path() : std::string();
  const uint64_t version =
      _impl->jobModel ? _impl->jobModel->getVersion() : 0;
  if (path != _impl->loadedPath || version != _impl->loadedVersion) {
    _impl->loadedPath = path;
    _impl->loadedVersion = version;
    _impl->session.reset();
    if (!path.empty())
      _impl->session = _impl->jobModel->openWorkerSession();
    if (_impl->session) {
      const auto inputs = _impl->session->inputSpecs();
      const auto [w, h] = inputs.empty()
                              ? std::pair<int, int>{0, 0}
                              : phPictureInputSize(inputs.front().shape);
      _impl->inputSize = w > 0 ? w : kDefaultInput;
    }
  }
  if (path.empty()) {
    _impl->error = "Choose the person detector (YOLOX, as the Body Tracker "
                   "uses).";
    return;
  }
  if (!_impl->session) {
    _impl->error = "The model does not load (an ML backend such as ONNX "
                   "Runtime may be off).";
    return;
  }
  const auto rgb =
      _impl->picture->format() == PhPixelFormat::RGB8
          ? std::shared_ptr<const PhImage>(_impl->picture)
          : PhImageOps::convert(*_impl->picture, PhPixelFormat::RGB8);
  float scale = 1.0f;
  auto input = rgb ? phDetectorInput(*rgb, _impl->inputSize, scale) : nullptr;
  if (!input) {
    _impl->error = "The picture cannot be read.";
    return;
  }
  const PhTensorMap found =
      _impl->session->run({{_impl->session->inputSpecs()[0].name, input}});
  if (found.find("dets") == found.end()) {
    _impl->error = "The model gives no \"dets\": it is not a person detector "
                   "as mmdeploy exports YOLOX.";
    return;
  }
  auto people = phDetectorPeople(found, scale, _impl->jobThreshold);
  if (_impl->jobMaxPeople > 0 &&
      people.size() > static_cast<size_t>(_impl->jobMaxPeople))
    people.resize(_impl->jobMaxPeople);

  const int w = rgb->width(), h = rgb->height();
  std::vector<float> rows;
  _impl->mask = std::make_shared<PhImage>(w, h, PhPixelFormat::R8);
  std::memset(_impl->mask->data(), 0, _impl->mask->totalBytes());
  _impl->shown = PhImageOps::convert(*rgb, PhPixelFormat::RGBA8);
  for (const PhPersonBox &person : people) {
    const float x0 = std::clamp(person.x1, 0.0f, static_cast<float>(w));
    const float y0 = std::clamp(person.y1, 0.0f, static_cast<float>(h));
    const float x1 = std::clamp(person.x2, 0.0f, static_cast<float>(w));
    const float y1 = std::clamp(person.y2, 0.0f, static_cast<float>(h));
    rows.insert(rows.end(), {x0, y0, x1 - x0, y1 - y0, person.score});
    for (int y = static_cast<int>(y0); y < static_cast<int>(std::ceil(y1)); ++y)
      std::memset(_impl->mask->data() + static_cast<size_t>(y) * w +
                      static_cast<int>(x0),
                  255,
                  static_cast<size_t>(std::ceil(x1)) - static_cast<int>(x0));
    if (_impl->shown) {
      const PhImagePainter paint{_impl->shown->data(), w, h};
      paint.line(x0, y0, x1, y0, 2, {40, 255, 80});
      paint.line(x1, y0, x1, y1, 2, {40, 255, 80});
      paint.line(x1, y1, x0, y1, 2, {40, 255, 80});
      paint.line(x0, y1, x0, y0, 2, {40, 255, 80});
    }
  }
  _impl->count = static_cast<int>(people.size());
  if (!people.empty())
    _impl->people = PhTensor::fromFloats(
        {static_cast<int64_t>(people.size()), 5}, rows.data());
}

void PhDetectPeopleNode::publishResult() {
  findOutput("people")->setValue(_impl->people ? PhVariant(_impl->people)
                                               : PhVariant());
  findOutput("count")->setValue(static_cast<double>(_impl->count));
  findOutput("mask")->setValue(_impl->mask ? PhVariant(_impl->mask)
                                           : PhVariant());
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  findOutput("error")->setValue(_impl->error);
  if (_impl->error.empty())
    trigger("done");
}

void PhDetectPeopleNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
}

PH_REGISTRATION {
  PhType<PhDetectPeopleNode>("DetectPeopleNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Detect People"))
      .property("model", &PhDetectPeopleNode::getModel,
                &PhDetectPeopleNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The person detector (.onnx): YOLOX as mmdeploy exports it -- "
            "the one the Body Tracker uses (rtmlib's yolox_tiny / yolox_m "
            "HumanArt).")
      .property("threshold", &PhDetectPeopleNode::getThreshold,
                &PhDetectPeopleNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Less sure than this is not a person.")
      .property("maxPeople", &PhDetectPeopleNode::getMaxPeople,
                &PhDetectPeopleNode::setMaxPeople)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "At most this many, the most certain; 0 is everyone found.");
}
