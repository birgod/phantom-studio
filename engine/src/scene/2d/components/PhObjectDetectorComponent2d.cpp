#include "scene/2d/components/PhObjectDetectorComponent2d.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhString.hpp"
#include "cv/PhClassNames.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhStrokeText.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/2d/components/PhSpriteComponent2d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <mutex>
#include <string_view>
#include <thread>

namespace {

// How tall a box's label is on screen.
constexpr float kLabelPixels = 13.0f;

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

double steadySeconds() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// The sprite on the node whose picture is looked at: one with a texture that
// has its pixels on the CPU.
PhSpriteComponent2d *pictureSprite(PhNode2d *node) {
  auto *sprite =
      node ? node->getEnabledComponent<PhSpriteComponent2d>() : nullptr;
  return sprite && sprite->getTexture() ? sprite : nullptr;
}

// One model and the detector open on it.
struct Slot {
  std::string loadedPath;
  // The model's version the session was opened at: an edit (its device, its
  // backend) or a reload bumps it, and the session is opened again. Only
  // then -- a model that does not load is tried once, not for every picture.
  uint64_t loadedVersion = 0;
  std::unique_ptr<PhObjectDetector> detector;

  // Empty when it is ready, or when there is no model and none is needed.
  std::string load(const PhModelResource *model) {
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

enum class Source { None, Sprite, Camera };

} // namespace

struct PhObjectDetectorComponent2d::Impl {
  PhObjectDetectorComponent2d *owner = nullptr;

  // Settings, read by the worker for each picture.
  mutable std::mutex mutex;
  std::condition_variable_any wake;
  PhRef<PhModelResource> model;
  PhRef<PhModelResource> extraModel;
  PhDetectionPlan plan;
  std::string classes;
  int inputSize = 0;
  bool imageNet = false;
  PhDetectorResize resize = PhDetectorResize::Native;
  // Bumped by every setting: the same picture is looked at again.
  uint64_t settingsRevision = 0;

  // Where the picture comes from, kept by the scene thread. A sprite's is
  // handed over when the worker asks for one; a camera's feed is read.
  Source source = Source::None;
  std::shared_ptr<PhCameraFeed> feed;
  bool wanting = false;
  std::shared_ptr<const PhImage> handed;
  double handedTime = 0.0;
  // What the worker found, waiting for the scene thread.
  std::vector<PhDetection> found;
  std::vector<std::string> foundNames;
  std::shared_ptr<const PhImage> foundPicture;
  PhVector2i foundSize = PhVector2i(0, 0);
  double foundTime = 0.0;
  uint64_t foundSequence = 0;
  // Feeds the worker held, to be let go of by the scene thread.
  std::vector<std::shared_ptr<PhCameraFeed>> retired;
  PhDiagnostic workerStatus = PhDiagnostic::notInUse();

  bool showBoxes = true;
  bool showLabels = true;
  // The scene thread's: what the property says.
  std::vector<PhDetection> detections;
  std::vector<std::string> names;
  std::shared_ptr<const PhImage> picture;
  PhVector2i size = PhVector2i(0, 0);
  double time = 0.0;
  uint64_t takenSequence = 0;
  PhStatus status;
  int framesDetected = 0;
  // The last picture handed: a sprite's texture gives the same one until it
  // has a new one.
  std::shared_ptr<const PhImage> lastHanded;

  std::jthread worker;

  void start() {
    if (worker.joinable())
      return;
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      wake.notify_all();
      worker.join();
    }
    std::lock_guard lock(mutex);
    feed.reset();
    retired.clear();
    handed.reset();
    lastHanded.reset();
    wanting = false;
    source = Source::None;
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

  // The sessions are this thread's: made and destroyed here.
  Slot main, extra;
  uint64_t seenRevision = ~uint64_t(0);
  // The camera's feed: what was looked at last.
  uint64_t seenFrames = 0;
  const PhCameraFeed *seenFeed = nullptr;
  size_t seenHash = 0;
  int seenWidth = 0, seenHeight = 0;
  // A sprite's: the last picture, looked at again when a setting changes.
  std::shared_ptr<const PhImage> lastImage;
  double lastTime = 0.0;
  // The model asset's class names, read again when what is written there or
  // the model changes (a file beside it is only looked for then).
  std::string namesPath, namesWritten;
  std::vector<std::string> names;
  bool namesRead = false;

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
    PhRef<PhModelResource> modelRef, extraRef;
    PhDetectionPlan jobPlan;
    std::string keep;
    int jobInputSize = 0;
    bool jobImageNet = false;
    PhDetectorResize jobResize = PhDetectorResize::Native;
    uint64_t revision = 0;
    Source from = Source::None;
    {
      std::lock_guard lock(mutex);
      modelRef = model;
      extraRef = extraModel;
      jobPlan = plan;
      keep = classes;
      jobInputSize = inputSize;
      jobImageNet = imageNet;
      jobResize = resize;
      revision = settingsRevision;
      from = source;
      if (from == Source::Camera)
        picture = feed;
    }
    const auto idle = [&](PhDiagnostic why) {
      report(std::move(why));
      std::unique_lock lock(mutex);
      wake.wait_for(lock, stop, std::chrono::milliseconds(30),
                    [] { return false; });
    };

    if (const std::string problem = main.load(modelRef.get());
        !problem.empty() || !main.detector) {
      idle(problem.empty() ? PhDiagnostic::info("Choose a detector model "
                                                "(.onnx: YOLOX or RT-DETR).")
                           : PhDiagnostic::error(problem));
      continue;
    }
    if (const std::string problem = extra.load(extraRef.get());
        !problem.empty()) {
      idle(PhDiagnostic::error("The extra model: " + problem));
      continue;
    }

    std::shared_ptr<const PhImage> image;
    double taken = 0.0;
    if (from == Source::Sprite) {
      {
        std::unique_lock lock(mutex);
        if (!handed) {
          wanting = true;
          wake.wait_for(lock, stop, std::chrono::milliseconds(50),
                        [&] { return handed != nullptr; });
        }
        image = std::move(handed);
        handed.reset();
        taken = handedTime;
        wanting = false;
      }
      if (!image) {
        // Nothing new: the last again, if what it is looked at with changed.
        if (!lastImage || revision == seenRevision) {
          if (!lastImage)
            report(PhDiagnostic::info("Waiting for the sprite's picture."));
          continue;
        }
        image = lastImage;
        taken = lastTime;
      }
      lastImage = image;
      lastTime = taken;
    } else if (from == Source::Camera) {
      if (!picture || !picture->hasFrame()) {
        idle(PhDiagnostic::info("Waiting for the camera's picture."));
        continue;
      }
      // Only a new picture is looked at again.
      if (picture.get() == seenFeed && picture->frameCount() == seenFrames &&
          revision == seenRevision) {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, stop, std::chrono::milliseconds(5),
                      [] { return false; });
        continue;
      }
      seenFeed = picture.get();
      seenFrames = picture->frameCount();
      image = picture->texture().acquireImage();
      taken = steadySeconds();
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
          image->height() == seenHeight && revision == seenRevision)
        continue;
      seenHash = hash;
      seenWidth = image->width();
      seenHeight = image->height();
    } else {
      idle(PhDiagnostic::info("Needs a sprite or a camera on this node."));
      continue;
    }
    seenRevision = revision;

    if (!image || !image->isValid()) {
      report(PhDiagnostic::error("The picture could not be read."));
      continue;
    }
    const PhPixelFormat format = image->format();
    const auto readable =
        format == PhPixelFormat::RGB8 || format == PhPixelFormat::RGBA8
            ? image
            : std::shared_ptr<const PhImage>(
                  PhImageOps::convert(*image, PhPixelFormat::RGB8));
    if (!readable) {
      report(PhDiagnostic::error("The picture's pixels cannot be read."));
      continue;
    }

    if (const PhModelResource *m = modelRef.get();
        !namesRead || m->path() != namesPath ||
        m->getClassNames() != namesWritten) {
      namesPath = m->path();
      namesWritten = m->getClassNames();
      namesRead = true;
      if (auto now = m->classNameList(); now != names) {
        names = std::move(now);
        // What a setting changed is looked at again: so is what new names
        // keep or leave out.
        seenRevision = ~uint64_t(0);
      }
    }
    std::vector<PhObjectDetector *> detectors;
    for (Slot *slot : {&main, &extra})
      if (slot->detector) {
        // One set of classes for both: an ensemble is of models of the same.
        slot->detector->setClassNames(names);
        slot->detector->setFreeInputSize(jobInputSize);
        slot->detector->setImageNetValues(jobImageNet);
        slot->detector->setResize(jobResize);
        detectors.push_back(slot->detector.get());
      }
    jobPlan.classes = classList(keep);
    const auto began = std::chrono::steady_clock::now();
    auto kept = phDetect(detectors, *readable, jobPlan);
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - began)
                          .count();
    std::lock_guard lock(mutex);
    found = std::move(kept);
    foundNames = main.detector->classNames();
    foundPicture = readable;
    foundSize = PhVector2i(readable->width(), readable->height());
    foundTime = taken;
    ++foundSequence;
    workerStatus = PhDiagnostic::ok(
        std::format("{} found in {}x{}, {:.0f} ms.", found.size(),
                    readable->width(), readable->height(), ms));
  }
  letGo();
}

PhObjectDetectorComponent2d::PhObjectDetectorComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->owner = this;
  _impl->plan.minScore = 0.3f;
}

PhObjectDetectorComponent2d::~PhObjectDetectorComponent2d() { _impl->stop(); }

#define PH_DETECTOR_MODEL(Getter, Setter, member, name)                        \
  PhRef<PhModelResource> PhObjectDetectorComponent2d::Getter() const {         \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhObjectDetectorComponent2d::Setter(PhRef<PhModelResource> model) {     \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member.getId() == model.getId())                              \
        return;                                                                \
      _impl->member = std::move(model);                                        \
      ++_impl->settingsRevision;                                               \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }
PH_DETECTOR_MODEL(getModel, setModel, model, "model")
PH_DETECTOR_MODEL(getExtraModel, setExtraModel, extraModel, "extraModel")
#undef PH_DETECTOR_MODEL

#define PH_DETECTOR_SETTING(Type, Getter, Setter, member, name, limit)         \
  Type PhObjectDetectorComponent2d::Getter() const {                           \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhObjectDetectorComponent2d::Setter(Type value) {                       \
    value = limit;                                                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
      ++_impl->settingsRevision;                                               \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_DETECTOR_SETTING(float, getMinScore, setMinScore, plan.minScore, "minScore",
                    std::clamp(value, 0.0f, 1.0f))
PH_DETECTOR_SETTING(float, getOverlap, setOverlap, plan.overlap, "overlap",
                    std::clamp(value, 0.0f, 1.0f))
PH_DETECTOR_SETTING(int, getInputSize, setInputSize, inputSize, "inputSize",
                    std::max(value, 0))
PH_DETECTOR_SETTING(bool, getImageNetValues, setImageNetValues, imageNet,
                    "imageNetValues", value)
PH_DETECTOR_SETTING(PhDetectorResize, getResize, setResize, resize, "resize",
                    value)
PH_DETECTOR_SETTING(PhDetectionMerge, getMerge, setMerge, plan.merge, "merge",
                    value)
PH_DETECTOR_SETTING(float, getSoftSigma, setSoftSigma, plan.softSigma,
                    "softSigma", std::max(value, 0.01f))
PH_DETECTOR_SETTING(bool, getFlip, setFlip, plan.flip, "flip", value)
PH_DETECTOR_SETTING(PhVector2f, getFocusMin, setFocusMin, plan.focusMin,
                    "focusMin", value)
PH_DETECTOR_SETTING(PhVector2f, getFocusMax, setFocusMax, plan.focusMax,
                    "focusMax", value)
PH_DETECTOR_SETTING(bool, getFocusOnly, setFocusOnly, plan.focusOnly,
                    "focusOnly", value)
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
    ++_impl->settingsRevision;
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

bool PhObjectDetectorComponent2d::getShowLabels() const {
  return _impl->showLabels;
}

void PhObjectDetectorComponent2d::setShowLabels(bool show) {
  if (_impl->showLabels == show)
    return;
  _impl->showLabels = show;
  notifyPropertyChanged("showLabels");
}

std::vector<PhDetection> PhObjectDetectorComponent2d::detections() const {
  return _impl->detections;
}

std::shared_ptr<const PhImage> PhObjectDetectorComponent2d::picture() const {
  return _impl->picture;
}

PhVector2i PhObjectDetectorComponent2d::pictureSize() const {
  return _impl->size;
}

double PhObjectDetectorComponent2d::pictureTime() const { return _impl->time; }

int PhObjectDetectorComponent2d::getCount() const {
  return static_cast<int>(_impl->detections.size());
}

std::string PhObjectDetectorComponent2d::getSummary() const {
  std::string summary;
  for (const auto &d : _impl->detections) {
    if (!summary.empty())
      summary += ", ";
    summary +=
        std::format("{} {:.2f}", phClassName(_impl->names, d.label), d.score);
  }
  return summary;
}

const std::vector<std::string> &
PhObjectDetectorComponent2d::classNames() const {
  return _impl->names;
}

std::string PhObjectDetectorComponent2d::getClassesInfo() const {
  return _impl->names.empty() ? "COCO's 80" : phJoinClassNames(_impl->names);
}

PhDiagnostic PhObjectDetectorComponent2d::getStatus() const {
  return _impl->status.get();
}

int PhObjectDetectorComponent2d::getFramesDetected() const {
  return _impl->framesDetected;
}

PhVector2f
PhObjectDetectorComponent2d::pixelToWorld(const PhVector2f &pixel) const {
  auto *node = getNode();
  if (auto *sprite = pictureSprite(node)) {
    // The picture's pixels may be another size than the texture's for a
    // step, while a stream changes resolution.
    const PhVector2i texture = sprite->pictureSize();
    const PhVector2i found = _impl->size;
    if (found.x() > 0 && found.y() > 0 && texture.x() > 0 &&
        (found.x() != texture.x() || found.y() != texture.y()))
      return sprite->pixelToWorld(
          {pixel.x() * texture.x() / static_cast<float>(found.x()),
           pixel.y() * texture.y() / static_cast<float>(found.y())});
    return sprite->pixelToWorld(pixel);
  }
  if (auto *camera =
          node ? node->getEnabledComponent<PhCameraComponent2d>() : nullptr)
    return camera->pixelToWorld(pixel);
  return pixel;
}

PhVector2f
PhObjectDetectorComponent2d::worldToPixel(const PhVector2f &world) const {
  auto *node = getNode();
  if (auto *sprite = pictureSprite(node)) {
    const PhVector2f p = sprite->worldToPixel(world);
    const PhVector2i texture = sprite->pictureSize();
    const PhVector2i found = _impl->size;
    if (found.x() > 0 && found.y() > 0 && texture.x() > 0 && texture.y() > 0 &&
        (found.x() != texture.x() || found.y() != texture.y()))
      return {p.x() * found.x() / static_cast<float>(texture.x()),
              p.y() * found.y() / static_cast<float>(texture.y())};
    return p;
  }
  if (auto *camera =
          node ? node->getEnabledComponent<PhCameraComponent2d>() : nullptr)
    return camera->worldToPixel(world);
  return world;
}

float PhObjectDetectorComponent2d::worldPerPixel(const PhVector2f &pixel) const {
  const PhVector2f a = pixelToWorld(pixel);
  const PhVector2f b = pixelToWorld(pixel + PhVector2f(1.0f, 0.0f));
  return std::hypot(b.x() - a.x(), b.y() - a.y());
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
  auto *sprite = pictureSprite(node);
  auto *camera =
      node ? node->getEnabledComponent<PhCameraComponent2d>() : nullptr;
  PhScene *scene = node ? node->getScene() : nullptr;
  if ((!sprite && (!camera || !scene)) || !getModel()) {
    _impl->stop();
    if (!_impl->detections.empty()) {
      _impl->detections.clear();
      notifyPropertyChanged("count");
      notifyPropertyChanged("summary");
    }
    _impl->status.info(!sprite && !camera
                           ? "Needs a sprite (its picture) or a camera on "
                             "this node."
                           : "Choose a detector model (.onnx).");
    return;
  }

  if (sprite) {
    // The sprite's own pixels, as its texture has them -- taken only when
    // the worker is ready for them, so a picture expanded from a video
    // frame is expanded once per look, not per frame.
    bool wanted = false;
    {
      std::lock_guard lock(_impl->mutex);
      _impl->feed.reset();
      _impl->source = Source::Sprite;
      wanted = _impl->wanting && !_impl->handed;
    }
    if (wanted) {
      PhTextureResource *texture = sprite->getTexture().get();
      auto image = texture ? texture->acquireImage() : nullptr;
      if (image && image != _impl->lastHanded) {
        _impl->lastHanded = image;
        {
          std::lock_guard lock(_impl->mutex);
          _impl->handed = std::move(image);
          _impl->handedTime = steadySeconds();
        }
        _impl->wake.notify_all();
      }
    }
  } else {
    // The camera's own picture, at its resolution: what its pixels -- and so
    // the boxes -- are counted in.
    const PhVector2i size = camera->getResolution();
    std::lock_guard lock(_impl->mutex);
    _impl->source = Source::Camera;
    _impl->handed.reset();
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
      _impl->names = _impl->foundNames;
      _impl->picture = std::move(_impl->foundPicture);
      _impl->size = _impl->foundSize;
      _impl->time = _impl->foundTime;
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
  if (!_impl->showBoxes)
    return;
  const auto box = [&](float x, float y, float w, float h, float width,
                       const PhColor &color) {
    const PhVector2f corners[4] = {pixelToWorld({x, y}),
                                   pixelToWorld({x + w, y}),
                                   pixelToWorld({x + w, y + h}),
                                   pixelToWorld({x, y + h})};
    PhVector3f points[5];
    for (int i = 0; i < 5; ++i)
      points[i] = PhVector3f(corners[i % 4].x(), corners[i % 4].y(), 0.0f);
    context.batch.addPolyline(points, 5, width, color);
  };
  // The part looked at again, as a frame.
  PhDetectionPlan plan;
  {
    std::lock_guard lock(_impl->mutex);
    plan = _impl->plan;
  }
  const PhVector2i size = _impl->size.x() > 0 ? _impl->size
                          : pictureSprite(getNode())
                              ? pictureSprite(getNode())->pictureSize()
                              : PhVector2i(0, 0);
  if (plan.focusMin != plan.focusMax && size.x() > 0 && size.y() > 0) {
    const float x0 = std::clamp(std::min(plan.focusMin.x(), plan.focusMax.x()),
                                0.0f, 1.0f),
                y0 = std::clamp(std::min(plan.focusMin.y(), plan.focusMax.y()),
                                0.0f, 1.0f),
                x1 = std::clamp(std::max(plan.focusMin.x(), plan.focusMax.x()),
                                0.0f, 1.0f),
                y1 = std::clamp(std::max(plan.focusMin.y(), plan.focusMax.y()),
                                0.0f, 1.0f);
    box(x0 * size.x(), y0 * size.y(), (x1 - x0) * size.x(),
        (y1 - y0) * size.y(), 1.0f, PhColor{0.7f, 0.7f, 0.7f, 1.0f});
  }
  for (const auto &d : _impl->detections) {
    const PhColor color = labelColor(d.label);
    box(d.x, d.y, d.width, d.height, d.score >= 0.5f ? 2.0f : 1.0f, color);
    if (_impl->showLabels)
      phAddStrokeLabel2d(context.batch, pixelToWorld({d.x, d.y}),
                         std::format("{} {:.2f}",
                                     phClassName(_impl->names, d.label),
                                     d.score),
                         kLabelPixels, context.worldPerPixel, color);
  }
}

PH_REGISTRATION {
  PhType<PhObjectDetectorComponent2d>("ObjectDetectorComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Finds things in the picture of the sprite on this node (or "
                 "in what its camera sees), with a YOLOX or DETR model")
      .property("model", &PhObjectDetectorComponent2d::getModel,
                &PhObjectDetectorComponent2d::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A detector (.onnx): YOLOX as Megvii's repository exports it "
            "(the raw [1, N, 85] head), the RT-DETR family (RT-DETRv2 / v4, "
            "D-FINE, DEIM) as their export_onnx.py exports it (labels, boxes, "
            "scores), or a bare DETR head (logits, pred_boxes)")
      .property("extraModel", &PhObjectDetectorComponent2d::getExtraModel,
                &PhObjectDetectorComponent2d::setExtraModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A second detector on the same pictures, its boxes merged with "
            "the first's: an ensemble (WBF is the merge for it). Empty for "
            "none")
      .property("minScore", &PhObjectDetectorComponent2d::getMinScore,
                &PhObjectDetectorComponent2d::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How sure it must be. Low (0.1) when a Detection Tracker "
            "follows: it uses the unsure ones to carry tracks on")
      .property("overlap", &PhObjectDetectorComponent2d::getOverlap,
                &PhObjectDetectorComponent2d::setOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Boxes overlapping more than this (intersection over union) are "
            "one thing, whatever class each says")
      .property("classes", &PhObjectDetectorComponent2d::getClasses,
                &PhObjectDetectorComponent2d::setClasses)
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"person, car\"); empty "
            "keeps all")
      .property("inputSize", &PhObjectDetectorComponent2d::getInputSize,
                &PhObjectDetectorComponent2d::setInputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "For a DETR exported with its picture's size left free: the "
            "square it is given (RF-DETR-S 512, -M 576). 0 is 640")
      .property("imageNetValues",
                &PhObjectDetectorComponent2d::getImageNetValues,
                &PhObjectDetectorComponent2d::setImageNetValues)
      .meta(PhMeta::Description,
            "For a bare DETR head whose graph does not normalise the "
            "picture: less ImageNet's mean over its deviation, not 0..1")
      .property("resize", &PhObjectDetectorComponent2d::getResize,
                &PhObjectDetectorComponent2d::setResize)
      .meta(PhMeta::Description,
            "How the picture is fitted to the model. Native: as it was "
            "trained. Letterbox: its aspect kept, the rest grey. Stretch: "
            "the aspect not kept")
      .property("merge", &PhObjectDetectorComponent2d::getMerge,
                &PhObjectDetectorComponent2d::setMerge)
      .meta(PhMeta::Description,
            "How overlapping boxes become one. NMS: the surest. Soft-NMS: "
            "the others kept, less sure the more they overlap it. WBF: "
            "averaged, surer the more looks agree")
      .property("softSigma", &PhObjectDetectorComponent2d::getSoftSigma,
                &PhObjectDetectorComponent2d::setSoftSigma)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Soft-NMS: how gently overlap lowers a score (larger is gentler)")
      .property("flip", &PhObjectDetectorComponent2d::getFlip,
                &PhObjectDetectorComponent2d::setFlip)
      .meta(PhMeta::Description,
            "Also look at the picture mirrored left to right, and merge: "
            "twice the time")
      .property("focusMin", &PhObjectDetectorComponent2d::getFocusMin,
                &PhObjectDetectorComponent2d::setFocusMin)
      .meta(PhMeta::Description,
            "A part of the picture looked at again on its own, filling the "
            "model's input -- far things are larger there: its top-left "
            "corner, as fractions of the picture. The same as Focus Max for "
            "none")
      .property("focusMax", &PhObjectDetectorComponent2d::getFocusMax,
                &PhObjectDetectorComponent2d::setFocusMax)
      .meta(PhMeta::Description,
            "The part's bottom-right corner, as fractions of the picture")
      .property("focusOnly", &PhObjectDetectorComponent2d::getFocusOnly,
                &PhObjectDetectorComponent2d::setFocusOnly)
      .meta(PhMeta::Description, "Look at the part only, not the whole")
      .property("showBoxes", &PhObjectDetectorComponent2d::getShowBoxes,
                &PhObjectDetectorComponent2d::setShowBoxes)
      .meta(PhMeta::Description, "Draw what is found over the editor's view")
      .property("showLabels", &PhObjectDetectorComponent2d::getShowLabels,
                &PhObjectDetectorComponent2d::setShowLabels)
      .meta(PhMeta::Description,
            "Write each box's class and score over it (\"car 0.82\")")
      .readonly_property("count", &PhObjectDetectorComponent2d::getCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("summary", &PhObjectDetectorComponent2d::getSummary)
      .meta(PhMeta::Transient, true)
      .readonly_property("classNames",
                         &PhObjectDetectorComponent2d::getClassesInfo)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The model's classes, by index: its Class Names, a file beside "
            "it, its metadata, or COCO's 80")
      .readonly_property("status", &PhObjectDetectorComponent2d::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("framesDetected",
                         &PhObjectDetectorComponent2d::getFramesDetected)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("detections", &PhObjectDetectorComponent2d::detections)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What was found in the last picture, most certain first, in its "
            "pixels (pixelToWorld puts them in the world)")
      .method("pixelToWorld", &PhObjectDetectorComponent2d::pixelToWorld)
      .params({"pixel"})
      .meta(PhMeta::ReadOnly, true)
      .method("worldToPixel", &PhObjectDetectorComponent2d::worldToPixel)
      .params({"world"})
      .meta(PhMeta::ReadOnly, true);
}
