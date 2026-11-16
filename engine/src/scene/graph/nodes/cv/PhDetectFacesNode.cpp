#include "scene/graph/nodes/cv/PhDetectFacesNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhFaceAnalysis.hpp"
#include "cv/PhFaceTracking.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/cv/PhFaceTrackerResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/device/PhFaceSensorNode.hpp"

#include <vector>

struct PhDetectFacesNode::Impl {
  std::string detector, landmarks, recogniser;
  PhRef<PhResource> detectorModel, landmarkModel, recogniserModel;
  float minScore = 0.0f;
  int maxFaces = 0;
  int smallestFace = 0;

  // The job's: what it was given, and what it found.
  PhFacePipeline pipeline;
  PhFaceSettings settings;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::vector<PhFace> faces;
  std::shared_ptr<PhImage> annotated;
  std::string error;
};

PhDetectFacesNode::PhDetectFacesNode() : _impl(std::make_unique<Impl>()) {
  setName("Detect Faces");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("faces", "tensor");
  addOutput("count", "number");
  addOutput("landmarks", "tensor");
  addOutput("descriptor", "tensor");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhDetectFacesNode::~PhDetectFacesNode() = default;

#define PH_FACE_NODE_SETTING(Type, Getter, Setter, member, name)               \
  Type PhDetectFacesNode::Getter() const { return _impl->member; }             \
  void PhDetectFacesNode::Setter(Type value) {                                 \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_FACE_NODE_SETTING(float, getMinScore, setMinScore, minScore, "minScore")
PH_FACE_NODE_SETTING(int, getMaxFaces, setMaxFaces, maxFaces, "maxFaces")
PH_FACE_NODE_SETTING(int, getSmallestFace, setSmallestFace, smallestFace,
                     "smallestFace")
#undef PH_FACE_NODE_SETTING

#define PH_FACE_NODE_WAY(Getter, Setter, member, name)                         \
  const std::string &PhDetectFacesNode::Getter() const {                       \
    return _impl->member;                                                      \
  }                                                                            \
  void PhDetectFacesNode::Setter(const std::string &value) {                   \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_FACE_NODE_WAY(getDetector, setDetector, detector, "detector")
PH_FACE_NODE_WAY(getLandmarks, setLandmarks, landmarks, "landmarks")
PH_FACE_NODE_WAY(getRecogniser, setRecogniser, recogniser, "recogniser")
#undef PH_FACE_NODE_WAY

#define PH_FACE_NODE_MODEL(Getter, Setter, member, name)                       \
  PhRef<PhResource> PhDetectFacesNode::Getter() const {                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhDetectFacesNode::Setter(PhRef<PhResource> model) {                    \
    if (_impl->member.shared() == model.shared())                              \
      return;                                                                  \
    _impl->member = std::move(model);                                          \
    notifyPropertyChanged(name);                                               \
  }
PH_FACE_NODE_MODEL(getDetectorModel, setDetectorModel, detectorModel,
                   "detectorModel")
PH_FACE_NODE_MODEL(getLandmarkModel, setLandmarkModel, landmarkModel,
                   "landmarkModel")
PH_FACE_NODE_MODEL(getRecogniserModel, setRecogniserModel, recogniserModel,
                   "recogniserModel")
#undef PH_FACE_NODE_MODEL

std::string PhDetectFacesNode::detectorChoices() const {
  return PhFaceTrackerResource::methodChoices(PhFaceStage::Detect, false);
}
std::string PhDetectFacesNode::detectorModelChoices() const {
  return PhFaceTrackerResource::modelChoices(_impl->detector);
}
std::string PhDetectFacesNode::landmarkChoices() const {
  return PhFaceTrackerResource::methodChoices(PhFaceStage::Landmarks, true);
}
std::string PhDetectFacesNode::landmarkModelChoices() const {
  return PhFaceTrackerResource::modelChoices(_impl->landmarks);
}
std::string PhDetectFacesNode::recogniserChoices() const {
  return PhFaceTrackerResource::methodChoices(PhFaceStage::Describe, true);
}
std::string PhDetectFacesNode::recogniserModelChoices() const {
  return PhFaceTrackerResource::modelChoices(_impl->recogniser);
}

bool PhDetectFacesNode::prepareJob() {
  auto *input = findInput("image");
  auto picture = input ? input->value().getAs<PhImage>() : nullptr;
  if (!picture)
    return false;
  // A new picture, or the same one with the ways changed.
  const uint64_t revision = getPropertyRevision();
  if (picture.get() == _impl->lastPicture && revision == _impl->lastRevision)
    return false;
  _impl->lastPicture = picture.get();
  _impl->lastRevision = revision;
  _impl->picture = std::move(picture);
  PhFaceSettings &settings = _impl->settings;
  settings.detector = _impl->detector;
  settings.detectorModel =
      PhFaceTrackerResource::modelFile(_impl->detectorModel.get());
  settings.landmarker = _impl->landmarks;
  settings.landmarkModel =
      PhFaceTrackerResource::modelFile(_impl->landmarkModel.get());
  settings.recogniser = _impl->recogniser;
  settings.recogniserModel =
      PhFaceTrackerResource::modelFile(_impl->recogniserModel.get());
  settings.minScore = _impl->minScore;
  settings.maxFaces = _impl->maxFaces;
  settings.smallestFace = _impl->smallestFace;
  return true;
}

void PhDetectFacesNode::runJob() {
  _impl->faces.clear();
  _impl->annotated = nullptr;
  _impl->error.clear();
  const PhImage &picture = *_impl->picture;
  if (!_impl->pipeline.configure(_impl->settings, _impl->error) ||
      !_impl->pipeline.detect(picture, _impl->faces, _impl->error))
    return;
  if (_impl->pipeline.canDescribe() && !_impl->faces.empty()) {
    std::vector<PhFace> largest{_impl->faces.front()};
    if (_impl->pipeline.describe(picture, largest, _impl->error))
      _impl->faces.front() = std::move(largest.front());
  }
  const PhCameraIntrinsics lens =
      phAssumedFaceLens(picture.width(), picture.height());
  for (PhFace &face : _impl->faces)
    if (const auto pose = phSolveHeadPose(face, lens)) {
      face.hasHead = true;
      face.headPosition = pose->position;
      face.headRotation = pose->rotation;
    }
  _impl->annotated = phDrawFaces(picture, _impl->faces);
}

void PhDetectFacesNode::publishResult() {
  const auto &faces = _impl->faces;
  constexpr int64_t kColumns = 8;
  std::vector<float> values;
  for (const PhFace &face : faces) {
    const PhVector3f angles =
        face.hasHead ? phHeadAngles(face.headRotation) : PhVector3f::Zero();
    values.insert(values.end(),
                  {face.x, face.y, face.width, face.height, face.score,
                   angles.x(), angles.y(), angles.z()});
  }
  findOutput("faces")->setValue(
      faces.empty() ? PhVariant()
                    : PhVariant(PhTensor::fromFloats(
                          {static_cast<int64_t>(faces.size()), kColumns},
                          values.data())));
  findOutput("count")->setValue(static_cast<double>(faces.size()));
  std::shared_ptr<PhTensor> points, descriptor;
  if (!faces.empty()) {
    const PhFace &largest = faces.front();
    if (!largest.landmarks.empty()) {
      std::vector<float> xy;
      for (const PhVector2f &point : largest.landmarks)
        xy.insert(xy.end(), {point.x(), point.y()});
      points = PhTensor::fromFloats(
          {static_cast<int64_t>(largest.landmarks.size()), 2}, xy.data());
    }
    if (!largest.descriptor.empty())
      descriptor = PhTensor::fromFloats(
          {static_cast<int64_t>(largest.descriptor.size())},
          largest.descriptor.data());
  }
  findOutput("landmarks")->setValue(points ? PhVariant(points) : PhVariant());
  findOutput("descriptor")
      ->setValue(descriptor ? PhVariant(descriptor) : PhVariant());
  findOutput("image")->setValue(_impl->annotated ? PhVariant(_impl->annotated)
                                                 : PhVariant());
  findOutput("error")->setValue(_impl->error);
  trigger("done");
}

void PhDetectFacesNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
}

PH_REGISTRATION {
  PhType<PhDetectFacesNode>("DetectFacesNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Detect Faces"))
      .method("detectorChoices", &PhDetectFacesNode::detectorChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("detectorModelChoices", &PhDetectFacesNode::detectorModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("landmarkChoices", &PhDetectFacesNode::landmarkChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("landmarkModelChoices", &PhDetectFacesNode::landmarkModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("recogniserChoices", &PhDetectFacesNode::recogniserChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("recogniserModelChoices",
              &PhDetectFacesNode::recogniserModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "detector",
          [](const PhDetectFacesNode &n) { return n.getDetector(); },
          [](PhDetectFacesNode &n, const std::string &v) { n.setDetector(v); })
      .meta(PhMeta::ProviderKind, "face")
      .meta("options_method", "detectorChoices")
      .meta(PhMeta::Description, "How faces are found (as a Face Tracker's).")
      .property("detectorModel", &PhDetectFacesNode::getDetectorModel,
                &PhDetectFacesNode::setDetectorModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "detectorModelChoices")
      .property(
          "landmarks",
          [](const PhDetectFacesNode &n) { return n.getLandmarks(); },
          [](PhDetectFacesNode &n, const std::string &v) { n.setLandmarks(v); })
      .meta(PhMeta::ProviderKind, "face")
      .meta("options_method", "landmarkChoices")
      .property("landmarkModel", &PhDetectFacesNode::getLandmarkModel,
                &PhDetectFacesNode::setLandmarkModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "landmarkModelChoices")
      .property(
          "recogniser",
          [](const PhDetectFacesNode &n) { return n.getRecogniser(); },
          [](PhDetectFacesNode &n, const std::string &v) {
            n.setRecogniser(v);
          })
      .meta(PhMeta::ProviderKind, "face")
      .meta("options_method", "recogniserChoices")
      .meta(PhMeta::Description,
            "With one, the largest face's descriptor comes out on "
            "`descriptor`.")
      .property("recogniserModel", &PhDetectFacesNode::getRecogniserModel,
                &PhDetectFacesNode::setRecogniserModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "recogniserModelChoices")
      .property("minScore", &PhDetectFacesNode::getMinScore,
                &PhDetectFacesNode::setMinScore)
      .property("maxFaces", &PhDetectFacesNode::getMaxFaces,
                &PhDetectFacesNode::setMaxFaces)
      .meta(PhMeta::Min, 0)
      .property("smallestFace", &PhDetectFacesNode::getSmallestFace,
                &PhDetectFacesNode::setSmallestFace)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The smallest face to look for, in pixels across; 0 is the "
            "detector's own (dlib's about 80). Smaller faces cost time: dlib "
            "enlarges the picture to find them.");
}
