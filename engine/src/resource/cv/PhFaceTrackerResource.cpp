#include "PhFaceTrackerResource.hpp"
#include "PhAiModelResource.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFaceServer.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhModelResource.hpp"
#include "PhReflection.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <thread>

namespace {

PhQuaternionf mirrored(const PhQuaternionf &q) {
  // Reflected across the plane x = 0, as a mirror facing the camera does.
  return PhQuaternionf(q.w(), q.x(), -q.y(), -q.z());
}

} // namespace

struct PhFaceTrackerResource::Impl {
  PhFaceTrackerResource *owner = nullptr;
  std::shared_ptr<PhFaceSensor> faces = std::make_shared<PhFaceSensor>("Faces");
  std::shared_ptr<PhExpressionSensor> expressions =
      std::make_shared<PhExpressionSensor>("Expressions");
  std::shared_ptr<PhPoseSensor> head = std::make_shared<PhPoseSensor>("Head");
  std::shared_ptr<PhCameraSensor> annotated =
      std::make_shared<PhCameraSensor>("Annotated");

  // Settings, read by the worker each picture.
  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> camera;
  std::string sensor;
  std::string detector, landmarks, recogniser;
  PhRef<PhResource> detectorModel, landmarkModel, recogniserModel;
  float minScore = 0.0f;
  int maxFaces = 0;
  int smallestFace = 0;
  float matchDistance = 0.0f;
  float smoothing = 0.5f;
  bool mirror = false;
  std::vector<PhFacePerson> people;
  std::string personName;
  PhFaceMeasures neutral;
  std::string status = "Not in use.";

  // Asked of the worker, answered on the next picture.
  std::condition_variable answered;
  std::vector<std::string> toEnrol;
  uint64_t enrolled = 0; // rises with each enrolment taken
  bool takeNeutral = false;

  std::jthread worker;
  std::atomic<float> rate{0.0f};
  std::atomic<uint64_t> seen{0};

  void report(std::string text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = std::move(text);
    }
    owner->notifyPropertyChanged("status");
  }

  void start() {
    stop();
    worker = std::jthread([this](std::stop_token token) { run(token); });
  }
  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    rate = 0.0f;
    owner->setStreaming(false);
  }

  void run(std::stop_token stop);
};

void PhFaceTrackerResource::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("Face Tracker");
  // Tracking finishes when it does; the scene's steps have deadlines.
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

  PhFacePipeline pipeline;
  PhFaceTracker tracker;
  uint64_t looked = 0;
  int64_t windowStart = PhFrameStamp::now();
  int inWindow = 0;
  bool streaming = false;

  while (!stop.stop_requested()) {
    std::shared_ptr<PhCameraSensor> picture;
    PhFaceSettings settings;
    PhFaceTrackerOptions options;
    bool flip = false;
    std::vector<PhFacePerson> known;
    PhFaceMeasures rest;
    float match = 0.0f;
    std::vector<std::string> enrol;
    bool wantNeutral = false;
    {
      std::lock_guard lock(mutex);
      if (auto *device = camera.get())
        picture = device->find<PhCameraSensor>(sensor);
      settings.detector = detector;
      settings.detectorModel = modelFile(detectorModel.get());
      settings.landmarker = landmarks;
      settings.landmarkModel = modelFile(landmarkModel.get());
      settings.recogniser = recogniser;
      settings.recogniserModel = modelFile(recogniserModel.get());
      settings.minScore = minScore;
      settings.maxFaces = maxFaces;
      settings.smallestFace = smallestFace;
      options.smoothing = smoothing;
      flip = mirror;
      known = people;
      rest = neutral;
      match = matchDistance;
      enrol = toEnrol;
      wantNeutral = takeNeutral;
    }
    tracker.setOptions(options);
    if (!picture) {
      report("Choose a camera.");
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    std::string error;
    if (!pipeline.configure(settings, error)) {
      report(error);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    // Nothing new to look at -- unless something was asked of the picture in
    // view, which a camera standing still never replaces.
    const uint64_t count = picture->frameCount();
    if (count == looked && enrol.empty() && !wantNeutral) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    looked = count;
    const auto frame = picture->latest();
    const auto image = frame ? phSensorPicture(*frame, {}) : nullptr;
    if (!image)
      continue;
    const int64_t timeNs =
        frame->stamp.hostTimeNs ? frame->stamp.hostTimeNs : PhFrameStamp::now();

    std::vector<PhFace> found;
    if (!pipeline.detect(*image, found, error)) {
      report(error);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      continue;
    }
    found = tracker.follow(std::move(found), timeNs);
    const PhFace *main = phMainFace(found);
    const size_t mainIndex =
        main ? static_cast<size_t>(main - found.data()) : found.size();

    // Who they are: the faces that want a look, and the largest when someone
    // is being enrolled.
    std::string said;
    if (pipeline.canDescribe()) {
      std::vector<size_t> which = tracker.wantLooking(timeNs);
      if (!enrol.empty() && main &&
          std::ranges::find(which, mainIndex) == which.end())
        which.push_back(mainIndex);
      std::vector<PhFace> described;
      for (const size_t i : which)
        described.push_back(found[i]);
      if (!described.empty() && !pipeline.describe(*image, described, error))
        said = error;
      const auto method = pipeline.recogniser();
      if (!enrol.empty() && main) {
        const auto it = std::ranges::find(which, mainIndex);
        const PhFace &look = described[static_cast<size_t>(it - which.begin())];
        if (!look.descriptor.empty()) {
          {
            std::lock_guard lock(mutex);
            for (const std::string &name : enrol) {
              people.push_back({name, look.descriptorSpace, look.descriptor});
              known.push_back(people.back());
            }
            toEnrol.clear();
            ++enrolled;
          }
          owner->notifyPropertyChanged("people");
          said = std::format("Enrolled {}.", enrol.back());
          answered.notify_all();
        }
      }
      if (method)
        tracker.looked(found, which, described, method->metric,
                       match > 0.0f ? match : method->threshold, known, timeNs);
    } else if (!enrol.empty()) {
      {
        std::lock_guard lock(mutex);
        toEnrol.clear();
      }
      said = "Choose a recogniser first: it is what tells people apart.";
      answered.notify_all();
    }

    // How each head is turned, and how the faces are set.
    PhCameraIntrinsics lens =
        frame->intrinsics.isValid()
            ? frame->intrinsics.resized(image->width(), image->height())
            : phAssumedFaceLens(image->width(), image->height());
    for (PhFace &face : found) {
      if (const auto pose = phSolveHeadPose(face, lens)) {
        face.hasHead = true;
        face.headPosition = pose->position;
        face.headRotation = pose->rotation;
      }
      if (const auto measures = phFaceMeasures(face))
        face.expressions = phFaceExpressions(*measures, rest);
    }
    main = phMainFace(found);
    if (wantNeutral) {
      const auto measures = main ? phFaceMeasures(*main) : std::nullopt;
      {
        std::lock_guard lock(mutex);
        takeNeutral = false;
        if (measures)
          neutral = *measures;
      }
      if (measures) {
        owner->notifyPropertyChanged("neutral");
        said = "This is the face at rest now.";
      } else {
        said = "Setting the face at rest needs a face in view with 68 "
               "points (dlib Landmarks with shape_predictor_68).";
      }
    }

    PhFaceFrame out;
    out.stamp = frame->stamp;
    out.width = image->width();
    out.height = image->height();
    out.intrinsics = lens;
    out.faces = found;
    faces->publish(std::move(out));
    if (main && !main->expressions.empty()) {
      PhExpressionFrame weights;
      weights.stamp = frame->stamp;
      weights.weights =
          flip ? phMirrorFaceExpressions(main->expressions) : main->expressions;
      expressions->publish(std::move(weights));
    }
    if (main && main->hasHead) {
      PhPoseFrame pose;
      pose.stamp = frame->stamp;
      pose.position = phHeadPositionInScene(main->headPosition);
      pose.rotation = phHeadRotationInScene(main->headRotation);
      if (flip) {
        pose.position.x() = -pose.position.x();
        pose.rotation = mirrored(pose.rotation);
      }
      head->publish(std::move(pose));
    }
    PhCameraFrame drawn;
    drawn.stamp = frame->stamp;
    drawn.intrinsics = frame->intrinsics;
    drawn.image = phDrawFaces(*image, found);
    annotated->publish(std::move(drawn));
    ++seen;
    if (!streaming) {
      streaming = true;
      owner->setStreaming(true);
    }

    ++inWindow;
    const int64_t now = PhFrameStamp::now();
    if (now - windowStart >= 1'000'000'000) {
      rate = static_cast<float>(inWindow * 1e9 / (now - windowStart));
      windowStart = now;
      inWindow = 0;
    }
    if (said.empty()) {
      std::string names;
      for (const PhFace &face : found)
        if (!face.person.empty())
          names += (names.empty() ? "" : ", ") + face.person;
      said = std::format("{} {} in view{}. {} with {:.0f} pictures a second.",
                         found.size(), found.size() == 1 ? "face" : "faces",
                         names.empty() ? "" : " (" + names + ")",
                         pipeline.detectorName(), rate.load());
    }
    report(said);
  }
  owner->setStreaming(false);
}

PhFaceTrackerResource::PhFaceTrackerResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->faces, _impl->expressions, _impl->head, _impl->annotated});
}

PhFaceTrackerResource::~PhFaceTrackerResource() { _impl->stop(); }

PhRef<PhSensorSourceResource> PhFaceTrackerResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera.shared();
}
void PhFaceTrackerResource::setCamera(PhRef<PhSensorSourceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera = camera.shared();
  }
  notifyPropertyChanged("camera");
}

const std::string &PhFaceTrackerResource::getSensor() const {
  return _impl->sensor;
}
void PhFaceTrackerResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}
std::string PhFaceTrackerResource::getSensorListStr() const {
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

#define PH_FACE_SETTING(Type, Getter, Setter, member, name)                    \
  Type PhFaceTrackerResource::Getter() const { return _impl->member; }         \
  void PhFaceTrackerResource::Setter(Type value) {                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

const std::string &PhFaceTrackerResource::getDetector() const {
  return _impl->detector;
}
void PhFaceTrackerResource::setDetector(const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->detector = method;
  }
  notifyPropertyChanged("detector");
}
const std::string &PhFaceTrackerResource::getLandmarks() const {
  return _impl->landmarks;
}
void PhFaceTrackerResource::setLandmarks(const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->landmarks = method;
  }
  notifyPropertyChanged("landmarks");
}
const std::string &PhFaceTrackerResource::getRecogniser() const {
  return _impl->recogniser;
}
void PhFaceTrackerResource::setRecogniser(const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->recogniser = method;
  }
  notifyPropertyChanged("recogniser");
}

PhRef<PhResource> PhFaceTrackerResource::getDetectorModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->detectorModel.shared();
}
void PhFaceTrackerResource::setDetectorModel(PhRef<PhResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->detectorModel = model.shared();
  }
  notifyPropertyChanged("detectorModel");
}
PhRef<PhResource> PhFaceTrackerResource::getLandmarkModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->landmarkModel.shared();
}
void PhFaceTrackerResource::setLandmarkModel(PhRef<PhResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->landmarkModel = model.shared();
  }
  notifyPropertyChanged("landmarkModel");
}
PhRef<PhResource> PhFaceTrackerResource::getRecogniserModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->recogniserModel.shared();
}
void PhFaceTrackerResource::setRecogniserModel(PhRef<PhResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->recogniserModel = model.shared();
  }
  notifyPropertyChanged("recogniserModel");
}

PH_FACE_SETTING(float, getMinScore, setMinScore, minScore, "minScore")
PH_FACE_SETTING(int, getMaxFaces, setMaxFaces, maxFaces, "maxFaces")
PH_FACE_SETTING(int, getSmallestFace, setSmallestFace, smallestFace,
                "smallestFace")
PH_FACE_SETTING(float, getSmoothing, setSmoothing, smoothing, "smoothing")
PH_FACE_SETTING(float, getMatchDistance, setMatchDistance, matchDistance,
                "matchDistance")
PH_FACE_SETTING(bool, getMirror, setMirror, mirror, "mirror")
#undef PH_FACE_SETTING

const std::vector<PhFacePerson> &PhFaceTrackerResource::getPeople() const {
  return _impl->people;
}
void PhFaceTrackerResource::setPeople(const std::vector<PhFacePerson> &people) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->people = people;
  }
  notifyPropertyChanged("people");
}

const std::string &PhFaceTrackerResource::getPersonName() const {
  return _impl->personName;
}
void PhFaceTrackerResource::setPersonName(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->personName = name;
  }
  notifyPropertyChanged("personName");
}

void PhFaceTrackerResource::enroll() {
  std::string name;
  {
    std::lock_guard lock(_impl->mutex);
    name = _impl->personName;
  }
  if (name.empty()) {
    _impl->report("Type the person's name first (Person Name).");
    return;
  }
  if (!_impl->worker.joinable()) {
    _impl->report("Not in use: show the tracker somewhere (its preview) "
                  "first.");
    return;
  }
  std::lock_guard lock(_impl->mutex);
  _impl->toEnrol.push_back(name);
}

bool PhFaceTrackerResource::enrollAs(const std::string &name) {
  if (name.empty() || !_impl->worker.joinable())
    return false;
  std::unique_lock lock(_impl->mutex);
  const uint64_t before = _impl->enrolled;
  _impl->toEnrol.push_back(name);
  _impl->answered.wait_for(lock, std::chrono::seconds(5), [&] {
    return _impl->enrolled != before || _impl->toEnrol.empty();
  });
  return _impl->enrolled != before;
}

void PhFaceTrackerResource::forget() {
  size_t removed = 0;
  std::string name;
  {
    std::lock_guard lock(_impl->mutex);
    name = _impl->personName;
    removed = std::erase_if(_impl->people, [&](const PhFacePerson &person) {
      return person.name == name;
    });
  }
  if (removed)
    notifyPropertyChanged("people");
  _impl->report(removed ? std::format("Forgot {}.", name)
                        : std::format("Nobody here is called '{}'.", name));
}

std::string PhFaceTrackerResource::getKnown() const {
  std::map<std::string, int> looks;
  {
    std::lock_guard lock(_impl->mutex);
    for (const PhFacePerson &person : _impl->people)
      ++looks[person.name];
  }
  std::string text;
  for (const auto &[name, count] : looks)
    text += std::format("{}{} ({})", text.empty() ? "" : ", ", name, count);
  return text.empty() ? "Nobody yet." : text;
}

const PhFaceMeasures &PhFaceTrackerResource::getNeutral() const {
  return _impl->neutral;
}
void PhFaceTrackerResource::setNeutral(const PhFaceMeasures &neutral) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->neutral = neutral;
  }
  notifyPropertyChanged("neutral");
}
void PhFaceTrackerResource::setNeutralFace() {
  std::lock_guard lock(_impl->mutex);
  _impl->takeNeutral = true;
}
void PhFaceTrackerResource::resetNeutralFace() { setNeutral({}); }

std::string PhFaceTrackerResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

float PhFaceTrackerResource::getRate() const { return _impl->rate; }

uint64_t PhFaceTrackerResource::getPicturesSeen() const { return _impl->seen; }

std::string PhFaceTrackerResource::methodChoices(PhFaceStage stage,
                                                 bool optional) {
  auto *server = PhEngine::getInstance().getSubsystem<PhFaceServer>();
  const auto methods =
      server ? server->getMethods(stage) : std::vector<PhFaceMethod>{};
  std::string choices;
  if (optional) {
    choices = "\tNone";
  } else {
    choices = "\tDefault";
    for (const PhFaceMethod &method : methods)
      if (!method.needsModel) {
        choices += " (" + method.name + ")";
        break;
      }
  }
  for (const PhFaceMethod &method : methods)
    choices += "\n" + method.name + "\t" + method.name;
  return choices;
}

std::string PhFaceTrackerResource::modelChoices(const std::string &method) {
  auto *server = PhEngine::getInstance().getSubsystem<PhFaceServer>();
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  const auto found = server ? server->findMethod(method) : std::nullopt;
  std::string choices = "\tNone";
  if (!assets || !found || found->modelType.empty())
    return choices;
  for (const std::string &path : assets->assetPathsOfType(found->modelType))
    if (const PhAsset *asset = assets->getByPath(path))
      choices +=
          "\n" + asset->id + "\t" + std::filesystem::path(path).stem().string();
  return choices;
}

std::string PhFaceTrackerResource::modelFile(const PhResource *model) {
  if (const auto *file = dynamic_cast<const PhAiModelResource *>(model))
    return file->filePath();
  if (const auto *network = dynamic_cast<const PhModelResource *>(model))
    return network->path();
  return {};
}

std::string PhFaceTrackerResource::detectorChoices() const {
  return methodChoices(PhFaceStage::Detect, false);
}

std::string PhFaceTrackerResource::detectorModelChoices() const {
  return modelChoices(getDetector());
}

std::string PhFaceTrackerResource::landmarkChoices() const {
  return methodChoices(PhFaceStage::Landmarks, true);
}

std::string PhFaceTrackerResource::landmarkModelChoices() const {
  return modelChoices(getLandmarks());
}

std::string PhFaceTrackerResource::recogniserChoices() const {
  return methodChoices(PhFaceStage::Describe, true);
}

std::string PhFaceTrackerResource::recogniserModelChoices() const {
  return modelChoices(getRecogniser());
}

void PhFaceTrackerResource::onEnable() {
  _impl->report("Looking.");
  _impl->start();
}

void PhFaceTrackerResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->toEnrol.clear();
  }
  _impl->answered.notify_all();
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhFaceMeasures>("FaceMeasures")
      .module("CV")
      .constructor<>()
      .property("eyeOpenRight", &PhFaceMeasures::eyeOpenRight)
      .property("eyeOpenLeft", &PhFaceMeasures::eyeOpenLeft)
      .property("mouthOpen", &PhFaceMeasures::mouthOpen)
      .property("mouthWidth", &PhFaceMeasures::mouthWidth)
      .property("smileRight", &PhFaceMeasures::smileRight)
      .property("smileLeft", &PhFaceMeasures::smileLeft)
      .property("browInnerRight", &PhFaceMeasures::browInnerRight)
      .property("browInnerLeft", &PhFaceMeasures::browInnerLeft)
      .property("browOuterRight", &PhFaceMeasures::browOuterRight)
      .property("browOuterLeft", &PhFaceMeasures::browOuterLeft);

  PhType<PhFaceTrackerResource>("FaceTrackerResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "mood-smile")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Face Tracker"))
      .type_meta(PhMeta::Description,
                 "Faces seen by a camera: where they are, their points, who "
                 "they are, their expressions and how the head is turned. The "
                 "ways of finding them come from plugins (dlib, OpenCV).")
      .method("getSensorListStr", &PhFaceTrackerResource::getSensorListStr)
      .property("camera", &PhFaceTrackerResource::getCamera,
                &PhFaceTrackerResource::setCamera)
      .meta(PhMeta::Description,
            "The camera whose picture is looked at: a webcam, a depth "
            "camera's Color.")
      .property(
          "sensor",
          [](const PhFaceTrackerResource &r) { return r.getSensor(); },
          [](PhFaceTrackerResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's picture. Empty is its first.")
      .method("detectorChoices", &PhFaceTrackerResource::detectorChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "detector",
          [](const PhFaceTrackerResource &r) { return r.getDetector(); },
          [](PhFaceTrackerResource &r, const std::string &v) {
            r.setDetector(v);
          })
      .meta("options_method", "detectorChoices")
      .meta(PhMeta::Description,
            "How faces are found: dlib HOG (quick, faces turned to the "
            "camera), dlib CNN (any angle, slow without a GPU), OpenCV Haar "
            "(quickest, least sure), OpenCV YuNet (sure and quick, gives five "
            "points). Default: the first that needs no model.")
      .method("detectorModelChoices",
              &PhFaceTrackerResource::detectorModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("detectorModel", &PhFaceTrackerResource::getDetectorModel,
                &PhFaceTrackerResource::setDetectorModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "detectorModelChoices")
      .meta(PhMeta::Description,
            "The detector's model, when it needs one: dlib CNN "
            "mmod_human_face_detector.dat, OpenCV YuNet "
            "face_detection_yunet_*.onnx.")
      .method("landmarkChoices", &PhFaceTrackerResource::landmarkChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "landmarks",
          [](const PhFaceTrackerResource &r) { return r.getLandmarks(); },
          [](PhFaceTrackerResource &r, const std::string &v) {
            r.setLandmarks(v);
          })
      .meta("options_method", "landmarkChoices")
      .meta(PhMeta::Description,
            "How the points on each face are found. Expressions need 68 "
            "(dlib Landmarks with shape_predictor_68_face_landmarks.dat).")
      .method("landmarkModelChoices",
              &PhFaceTrackerResource::landmarkModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("landmarkModel", &PhFaceTrackerResource::getLandmarkModel,
                &PhFaceTrackerResource::setLandmarkModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "landmarkModelChoices")
      .meta(PhMeta::Description,
            "dlib's shape_predictor_68_face_landmarks.dat (68 points: "
            "expressions; not for commercial use) or "
            "shape_predictor_5_face_landmarks.dat (5).")
      .method("recogniserChoices", &PhFaceTrackerResource::recogniserChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "recogniser",
          [](const PhFaceTrackerResource &r) { return r.getRecogniser(); },
          [](PhFaceTrackerResource &r, const std::string &v) {
            r.setRecogniser(v);
          })
      .meta("options_method", "recogniserChoices")
      .meta(PhMeta::Description,
            "How people are told apart: dlib ResNet (needs dlib Landmarks), "
            "OpenCV SFace (needs five points: YuNet, or 68).")
      .method("recogniserModelChoices",
              &PhFaceTrackerResource::recogniserModelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("recogniserModel", &PhFaceTrackerResource::getRecogniserModel,
                &PhFaceTrackerResource::setRecogniserModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "recogniserModelChoices")
      .meta(PhMeta::Description,
            "dlib_face_recognition_resnet_model_v1.dat, or OpenCV's "
            "face_recognition_sface_*.onnx.")
      .property("minScore", &PhFaceTrackerResource::getMinScore,
                &PhFaceTrackerResource::setMinScore)
      .meta(PhMeta::Description,
            "Faces the detector is less sure of are left out, on its own "
            "scale (dlib HOG and CNN from about -1, YuNet 0 to 1).")
      .property("maxFaces", &PhFaceTrackerResource::getMaxFaces,
                &PhFaceTrackerResource::setMaxFaces)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "The largest so many faces; 0 is all.")
      .property("smallestFace", &PhFaceTrackerResource::getSmallestFace,
                &PhFaceTrackerResource::setSmallestFace)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The smallest face to look for, in pixels across; 0 is the "
            "detector's own (dlib's about 80). Smaller faces cost time: dlib "
            "enlarges the picture to find them.")
      .property("matchDistance", &PhFaceTrackerResource::getMatchDistance,
                &PhFaceTrackerResource::setMatchDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far a face may be from someone's looks and still be them, in "
            "the recogniser's measure. 0 is its own: dlib ResNet 0.6, OpenCV "
            "SFace 0.637 (lenient: alike strangers come within it; 0.55 is "
            "stricter).")
      .property("smoothing", &PhFaceTrackerResource::getSmoothing,
                &PhFaceTrackerResource::setSmoothing)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much jitter is taken out of the boxes and points. More is "
            "steadier and slower.")
      .property("mirror", &PhFaceTrackerResource::getMirror,
                &PhFaceTrackerResource::setMirror)
      .meta(PhMeta::Description,
            "Left for right, as in a mirror: the performer's right eye shuts "
            "the figure's left.")
      .property("personName", &PhFaceTrackerResource::getPersonName,
                &PhFaceTrackerResource::setPersonName)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The name Enroll and Forget act on.")
      .readonly_property("known", &PhFaceTrackerResource::getKnown)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The people it knows, with how many looks at each.")
      .property("people", &PhFaceTrackerResource::getPeople,
                &PhFaceTrackerResource::setPeople)
      .meta(PhMeta::EditorVisible, false)
      .property("neutral", &PhFaceTrackerResource::getNeutral,
                &PhFaceTrackerResource::setNeutral)
      .meta(PhMeta::EditorVisible, false)
      .method("enroll", &PhFaceTrackerResource::enroll)
      .meta(PhMeta::AssetAction, "Enroll")
      .meta(PhMeta::Description,
            "Takes the largest face in view as Person Name. Enroll again "
            "from another angle or light for a surer recognition.")
      .method("enrollAs", &PhFaceTrackerResource::enrollAs)
      .params({"name"})
      .meta(PhMeta::Description,
            "Takes the largest face in view as the person named, and waits: "
            "true when it was taken.")
      .method("forget", &PhFaceTrackerResource::forget)
      .meta(PhMeta::AssetAction, "Forget")
      .meta(PhMeta::Description, "Forgets everything of Person Name.")
      .method("setNeutralFace", &PhFaceTrackerResource::setNeutralFace)
      .meta(PhMeta::AssetAction, "Set Face At Rest")
      .meta(PhMeta::Description,
            "The largest face as it is now is the face at rest: eyes open, "
            "mouth closed, brows down. Its expressions read from there.")
      .method("resetNeutralFace", &PhFaceTrackerResource::resetNeutralFace)
      .meta(PhMeta::AssetAction, "Reset Face At Rest")
      .readonly_property("status", &PhFaceTrackerResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("rate", &PhFaceTrackerResource::getRate)
      .meta(PhMeta::Transient, true)
      .readonly_property("picturesSeen",
                         &PhFaceTrackerResource::getPicturesSeen)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false);
}
