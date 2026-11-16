#include "scene/2d/components/PhObjectDetectorComponent2d.hpp"

#include "core/PhImage.hpp"
#include "core/PhString.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <string_view>
#include <thread>

namespace {

// A colour of its own for each class, far apart for neighbouring labels.
PhColor labelColor(int label) {
  const float hue = std::fmod(label * 0.618034f, 1.0f) * 6.0f;
  const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
  const int sector = static_cast<int>(hue);
  const float r[] = {1, x, 0, 0, x, 1};
  const float g[] = {x, 1, 1, x, 0, 0};
  const float b[] = {0, 0, x, 1, 1, x};
  return {0.25f + 0.75f * r[sector], 0.25f + 0.75f * g[sector],
          0.25f + 0.75f * b[sector], 1.0f};
}

std::vector<std::string> classList(const std::string &classes) {
  std::vector<std::string> names;
  for (const auto part : PhString::split(classes, ','))
    if (const auto name = PhString::trim(part); !name.empty())
      names.push_back(PhString::toLower(name));
  return names;
}

} // namespace

struct PhObjectDetectorComponent2d::Impl {
  PhObjectDetectorComponent2d *owner = nullptr;

  // Settings, read by the worker for each picture.
  mutable std::mutex mutex;
  PhRef<PhModelResource> model;
  float minScore = 0.3f;
  float overlap = 0.45f;
  std::string classes;
  // The picture to look at: the feed of the camera on this node, kept by the
  // scene thread.
  std::shared_ptr<PhCameraFeed> feed;
  // What the worker found, waiting for the scene thread.
  std::vector<PhDetection> found;
  uint64_t foundSequence = 0;
  // Feeds the worker held, to be let go of by the scene thread.
  std::vector<std::shared_ptr<PhCameraFeed>> retired;
  PhDiagnostic workerStatus = PhDiagnostic::notInUse();

  bool showBoxes = true;
  // The scene thread's: what the property says.
  std::vector<PhDetection> detections;
  uint64_t takenSequence = 0;
  PhStatus status;
  int framesDetected = 0;

  std::jthread worker;

  void start() {
    if (worker.joinable())
      return;
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    std::lock_guard lock(mutex);
    feed.reset();
    retired.clear();
  }

  void report(PhDiagnostic diagnostic) {
    std::lock_guard lock(mutex);
    workerStatus = std::move(diagnostic);
  }

  void run(std::stop_token stop);
};

void PhObjectDetectorComponent2d::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("ObjectDetector");
  // A detection finishes when it does; the scene's steps have deadlines.
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

  // The session is this thread's: made and destroyed here.
  std::unique_ptr<PhObjectDetector> detector;
  std::string modelPath;
  uint64_t seenFrames = 0;
  const PhCameraFeed *seenFeed = nullptr;
  size_t seenHash = 0;
  int seenWidth = 0, seenHeight = 0;
  std::string seenClasses;
  float seenScore = -1.0f, seenOverlap = -1.0f;

  // ⚠️ The last to hold a feed destroys its texture, and the scene may have
  // let go of this one meanwhile: handed back rather than dropped here, so it
  // goes on the scene thread, in updateContent, under the GPU lock. Not taken
  // here: the scene thread joins this one under that lock.
  std::shared_ptr<PhCameraFeed> picture;
  const auto letGo = [&] {
    if (!picture)
      return;
    std::lock_guard lock(mutex);
    retired.push_back(std::move(picture));
    picture.reset();
  };
  while (!stop.stop_requested()) {
    letGo();
    PhRef<PhModelResource> modelRef;
    float score = 0.3f, iou = 0.45f;
    std::string keep;
    {
      std::lock_guard lock(mutex);
      picture = feed;
      modelRef = model;
      score = minScore;
      iou = overlap;
      keep = classes;
    }
    const auto idle = [&](PhDiagnostic why) {
      report(std::move(why));
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
    };

    const PhModelResource *modelResource = modelRef.get();
    const std::string path = modelResource ? modelResource->path() : "";
    if (path != modelPath) {
      modelPath = path;
      detector.reset();
      seenFeed = nullptr;
      seenWidth = 0;
      if (modelResource)
        detector = std::make_unique<PhObjectDetector>(
            modelResource->openWorkerSession());
    }
    if (!detector) {
      idle(PhDiagnostic::info(
          "Choose a detector model (.onnx: YOLOX or RT-DETR)."));
      continue;
    }
    if (!detector->isValid()) {
      idle(PhDiagnostic::error(detector->problem()));
      continue;
    }
    if (!picture || !picture->hasFrame()) {
      idle(PhDiagnostic::info("Waiting for the camera's picture."));
      continue;
    }
    // Only a new picture is looked at again.
    if (picture.get() == seenFeed && picture->frameCount() == seenFrames) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    seenFeed = picture.get();
    seenFrames = picture->frameCount();

    const auto image = picture->texture().acquireImage();
    if (!image || !image->isValid()) {
      idle(PhDiagnostic::error("The camera's picture could not be read."));
      continue;
    }
    // ⚠️ The same picture drawn again is not new. Taking an answer redraws
    // the scene (hasLiveContent), and with it the feed: without this, every
    // answer asked for the next and a still scene was looked at every step.
    const size_t hash = std::hash<std::string_view>{}(std::string_view(
        reinterpret_cast<const char *>(image->data()), image->totalBytes()));
    if (hash == seenHash && image->width() == seenWidth &&
        image->height() == seenHeight && keep == seenClasses &&
        score == seenScore && iou == seenOverlap)
      continue;
    seenHash = hash;
    seenWidth = image->width();
    seenHeight = image->height();
    seenClasses = keep;
    seenScore = score;
    seenOverlap = iou;
    const auto began = std::chrono::steady_clock::now();
    auto found = detector->detect(*image, score, iou);
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - began)
                          .count();
    if (const auto names = classList(keep); !names.empty())
      std::erase_if(found, [&](const PhDetection &d) {
        return std::ranges::find(names, std::string(phCocoLabel(d.label))) ==
               names.end();
      });
    std::lock_guard lock(mutex);
    this->found = std::move(found);
    ++foundSequence;
    workerStatus = PhDiagnostic::ok(
        std::format("{} found in {}x{}, {:.0f} ms.", this->found.size(),
                    image->width(), image->height(), ms));
  }
  letGo();
}

PhObjectDetectorComponent2d::PhObjectDetectorComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->owner = this;
}

PhObjectDetectorComponent2d::~PhObjectDetectorComponent2d() { _impl->stop(); }

PhRef<PhModelResource> PhObjectDetectorComponent2d::getModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}

void PhObjectDetectorComponent2d::setModel(PhRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->model.getId() == model.getId())
      return;
    _impl->model = std::move(model);
  }
  notifyPropertyChanged("model");
}

#define PH_DETECTOR_SETTING(Type, Getter, Setter, member, name)                \
  Type PhObjectDetectorComponent2d::Getter() const {                           \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhObjectDetectorComponent2d::Setter(Type value) {                       \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_DETECTOR_SETTING(float, getMinScore, setMinScore, minScore, "minScore")
PH_DETECTOR_SETTING(float, getOverlap, setOverlap, overlap, "overlap")
#undef PH_DETECTOR_SETTING

const std::string &PhObjectDetectorComponent2d::getClasses() const {
  return _impl->classes;
}

void PhObjectDetectorComponent2d::setClasses(const std::string &classes) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->classes == classes)
      return;
    _impl->classes = classes;
  }
  notifyPropertyChanged("classes");
}

bool PhObjectDetectorComponent2d::getShowBoxes() const {
  return _impl->showBoxes;
}

void PhObjectDetectorComponent2d::setShowBoxes(bool show) {
  if (_impl->showBoxes == show)
    return;
  _impl->showBoxes = show;
  notifyPropertyChanged("showBoxes");
}

std::vector<PhDetection> PhObjectDetectorComponent2d::detections() const {
  return _impl->detections;
}

int PhObjectDetectorComponent2d::getCount() const {
  return static_cast<int>(_impl->detections.size());
}

std::string PhObjectDetectorComponent2d::getSummary() const {
  std::string summary;
  for (const auto &d : _impl->detections) {
    if (!summary.empty())
      summary += ", ";
    summary += std::format("{} {:.2f}", phCocoLabel(d.label), d.score);
  }
  return summary;
}

PhDiagnostic PhObjectDetectorComponent2d::getStatus() const {
  return _impl->status.get();
}

int PhObjectDetectorComponent2d::getFramesDetected() const {
  return _impl->framesDetected;
}

// Only while an answer waits to be taken: the step that takes it draws it, and
// a scene holding still -- whose picture does not change -- is not drawn again
// for nothing (nor looked at again).
bool PhObjectDetectorComponent2d::hasLiveContent() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->foundSequence != _impl->takenSequence ||
         _impl->workerStatus != _impl->status.get();
}

void PhObjectDetectorComponent2d::onUpdateContent() {
  // Under the GPU lock (the content phase): where a feed may be destroyed.
  std::vector<std::shared_ptr<PhCameraFeed>> retired;
  {
    std::lock_guard lock(_impl->mutex);
    retired.swap(_impl->retired);
  }
  retired.clear();

  auto *node = getNode();
  auto *camera =
      node ? node->getEnabledComponent<PhCameraComponent2d>() : nullptr;
  PhScene *scene = node ? node->getScene() : nullptr;
  if (!camera || !scene || !getModel()) {
    _impl->stop();
    if (!_impl->detections.empty()) {
      _impl->detections.clear();
      notifyPropertyChanged("count");
      notifyPropertyChanged("summary");
    }
    _impl->status.info(!camera ? "Needs a camera on this node."
                               : "Choose a detector model (.onnx).");
    return;
  }

  // The camera's own picture, at its resolution: what its pixels -- and so
  // the boxes -- are counted in.
  const PhVector2i size = camera->getResolution();
  {
    std::lock_guard lock(_impl->mutex);
    const auto &feed = _impl->feed;
    if (!feed || feed->cameraId() != camera->getId() ||
        feed->sceneId() != scene->getId() || feed->width() != size.x() ||
        feed->height() != size.y())
      _impl->feed = PhCameraFeed::acquire(scene->getId(), camera->getId(),
                                          size.x(), size.y());
  }
  _impl->start();

  PhDiagnostic status;
  bool changed = false;
  {
    std::lock_guard lock(_impl->mutex);
    status = _impl->workerStatus;
    if (_impl->foundSequence != _impl->takenSequence) {
      _impl->takenSequence = _impl->foundSequence;
      _impl->detections = _impl->found;
      ++_impl->framesDetected;
      changed = true;
    }
  }
  if (changed) {
    notifyPropertyChanged("count");
    notifyPropertyChanged("summary");
  }
  _impl->status.report(std::move(status));
}

void PhObjectDetectorComponent2d::onUnload() {
  _impl->stop();
  _impl->detections.clear();
}

void PhObjectDetectorComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *node = getNode();
  auto *camera =
      node ? node->getEnabledComponent<PhCameraComponent2d>() : nullptr;
  if (!_impl->showBoxes || !camera)
    return;
  for (const auto &d : _impl->detections) {
    const PhVector2f corners[4] = {
        camera->pixelToWorld({d.x, d.y}),
        camera->pixelToWorld({d.x + d.width, d.y}),
        camera->pixelToWorld({d.x + d.width, d.y + d.height}),
        camera->pixelToWorld({d.x, d.y + d.height})};
    PhVector3f points[5];
    for (int i = 0; i < 5; ++i)
      points[i] = PhVector3f(corners[i % 4].x(), corners[i % 4].y(), 0.0f);
    context.batch.addPolyline(points, 5, 2.0f, labelColor(d.label));
  }
}

PH_REGISTRATION {
  PhType<PhObjectDetectorComponent2d>("ObjectDetectorComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::RequiresComponents, "CameraComponent2d")
      .type_meta(PhMeta::Description,
                 "Finds things in what the camera on this node sees, with a "
                 "YOLOX or RT-DETR model")
      .property("model", &PhObjectDetectorComponent2d::getModel,
                &PhObjectDetectorComponent2d::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A detector (.onnx): YOLOX as Megvii's repository exports it "
            "(the raw [1, N, 85] head), or the RT-DETR family (RT-DETRv2 / "
            "v4, D-FINE, DEIM) as their export_onnx.py exports it (labels, "
            "boxes, scores)")
      .property("minScore", &PhObjectDetectorComponent2d::getMinScore,
                &PhObjectDetectorComponent2d::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How sure it must be (YOLOX: objectness times the class's "
            "score)")
      .property("overlap", &PhObjectDetectorComponent2d::getOverlap,
                &PhObjectDetectorComponent2d::setOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Boxes overlapping more than this (intersection over union) are "
            "one thing (YOLOX's; a DETR gives one box for one thing)")
      .property("classes", &PhObjectDetectorComponent2d::getClasses,
                &PhObjectDetectorComponent2d::setClasses)
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"person, car\"); empty "
            "keeps all")
      .property("showBoxes", &PhObjectDetectorComponent2d::getShowBoxes,
                &PhObjectDetectorComponent2d::setShowBoxes)
      .meta(PhMeta::Description, "Draw what is found over the editor's view")
      .readonly_property("count", &PhObjectDetectorComponent2d::getCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("summary", &PhObjectDetectorComponent2d::getSummary)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhObjectDetectorComponent2d::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("framesDetected",
                         &PhObjectDetectorComponent2d::getFramesDetected)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("detections", &PhObjectDetectorComponent2d::detections)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What was found in the last picture, most certain first, in the "
            "camera's pixels (its pixelToWorld puts them in the world)");
}
