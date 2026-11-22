#include "resource/cv/PhChangeDetectorResource.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include "core/PhPointCloud.hpp"
#include "cv/PhMapChanges.hpp"
#include "cv/PhObjects3d.hpp"
#include "cv/PhPointCloudRegistration.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

namespace {

// How long a depth frame waits for the pose of when it was taken.
constexpr int64_t kPoseWaitNs = 500'000'000;
// Until a reference read from a file is found in today's map, it is looked
// for again as often as this; once found, this often while the map grows.
constexpr int64_t kSeekNs = 2'000'000'000;
constexpr int64_t kRefindNs = 10'000'000'000;
// Fewer points of today's map than this cannot be told apart from anywhere.
constexpr uint32_t kFewestToAlign = 200;

const std::vector<std::string> kNames = {"added", "removed"};

PhMatrix4f matrixOf(const PhPoseFrame &pose) {
  PhMatrix4f m = PhMatrix4f::Identity();
  const PhMatrix3f turn = pose.rotation.normalized().toRotationMatrix();
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c)
      m(r, c) = turn(r, c);
    m(r, 3) = pose.position[r];
  }
  return m;
}

std::shared_ptr<PhPointCloud> cloudOf(const std::vector<PhVector3f> &points) {
  std::vector<PhPointCloud::Point> out;
  out.reserve(points.size());
  for (const PhVector3f &p : points)
    out.push_back({p, PhColor::White, 0.0f});
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(out);
  return cloud;
}

std::vector<PhVector3f> pointsOf(const PhPointCloud &cloud) {
  std::vector<PhVector3f> points(cloud.getPointCount());
  for (uint32_t i = 0; i < points.size(); ++i)
    cloud.readPosition(i, points[i]);
  return points;
}

// Whether two alignments put things within a few centimetres and degrees of
// each other: the same answer, a little better or worse.
bool near(const PhMatrix4f &a, const PhMatrix4f &b) {
  const Eigen::Matrix4f d = a.toEigen().inverse() * b.toEigen();
  const float turn =
      Eigen::AngleAxisf(Eigen::Matrix3f(d.block<3, 3>(0, 0))).angle();
  return d.block<3, 1>(0, 3).norm() < 0.3f && turn < 0.1f;
}

// One search for the reference in today's map, on its own thread.
struct Search {
  std::mutex mutex;
  bool done = false;
  bool ok = false;
  PhRegistration found;
  std::string error;
};

} // namespace

struct PhChangeDetectorResource::Impl {
  PhChangeDetectorResource *owner = nullptr;
  std::shared_ptr<PhPointCloudSensor> changes =
      std::make_shared<PhPointCloudSensor>("Changes");
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> source, poseSource, referenceSource;
  std::string sensor, poseSensor, referenceSensor, mapSensor;
  std::string referenceFile, alignMethod;
  bool upright = true;
  float learnTime = 2.0f;
  PhMapChangeOptions options;
  std::atomic<bool> retake{false};
  std::atomic<bool> saveAsked{false};
  std::atomic<int> referencePoints{0};
  std::atomic<bool> aligned{false};
  std::atomic<float> alignFitness{0.0f};
  // Today's map -> the reference's frame; identity unless the reference came
  // from a file. Written by the worker.
  PhMatrix4f mapToReference = PhMatrix4f::Identity();

  void run(std::stop_token stop);
};

void PhChangeDetectorResource::Impl::run(std::stop_token stop) {
  PhMapChangeDetector detector;
  PhStandingObjects standing;
  uint64_t seen = 0, published = 0;
  int64_t learnStartNs = 0, waitingSinceNs = 0;
  uint32_t looks = 0;
  std::shared_ptr<PhDepthSensor> from;

  // A reference read from a file was made in another map: where it lies in
  // today's is searched for, with today's map (the pose source's, or learnt
  // from the camera as a reference is) and the reference's shapes.
  bool fromFile = false;
  std::string fileError;
  std::shared_ptr<const PhPointCloud> referenceCloud;
  PhMapChangeDetector today;
  uint32_t todayLooks = 0;
  int64_t todayStartNs = 0;
  std::shared_ptr<const PhPointCloud> todayCloud;
  uint64_t todayVersion = 0, searchedVersion = 0;
  std::shared_ptr<Search> search;
  std::jthread searching;
  int64_t searchedAtNs = 0;
  std::optional<PhRegistration> kept;
  std::string searchError;

  const auto setAlignment = [&](const std::optional<PhRegistration> &found) {
    std::lock_guard lock(mutex);
    mapToReference = found ? found->transform : PhMatrix4f::Identity();
    aligned = found.has_value();
    alignFitness = found ? found->fitness : 0.0f;
  };

  const auto publish = [&](const PhSensorStamp &stamp) {
    // Found against the reference, told in today's map: where the pose,
    // today's map and whatever is driven by them are.
    const Eigen::Matrix4f back = mapToReference.toEigen().inverse();
    const Eigen::Vector3f forward = back.block<3, 3>(0, 0).col(2);
    const float turn = std::atan2(forward.x(), forward.z());
    const auto there = [&](const PhVector3f &p) {
      const Eigen::Vector4f q = back * Eigen::Vector4f(p.x(), p.y(), p.z(), 1);
      return PhVector3f(q.x(), q.y(), q.z());
    };
    std::vector<PhPointCloud::Point> points;
    for (const PhVector3f &p : detector.added())
      points.push_back({there(p), PhColor(0.2f, 0.9f, 0.3f), 0.0f});
    for (const PhVector3f &p : detector.removed())
      points.push_back({there(p), PhColor(0.95f, 0.2f, 0.2f), 1.0f});
    auto cloud = std::make_shared<PhPointCloud>();
    cloud->setPoints(points);
    changes->publish(PhPointCloudFrame{stamp, std::move(cloud), 0.0f, 0.0f});
    PhObjectFrame frame;
    frame.stamp = stamp;
    frame.objects = standing.update(detector.things(), kNames);
    for (PhTrackedObject &object : frame.objects) {
      object.position = there(object.position);
      // Either way along a box is the same box: within a half turn.
      object.yaw = std::remainder(object.yaw + turn, std::numbers::pi_v<float>);
    }
    objects->publish(std::move(frame));
  };

  const auto forget = [&] {
    detector.clear();
    standing.clear();
    learnStartNs = 0;
    looks = 0;
    referencePoints = 0;
    published = 0;
    fromFile = false;
    fileError.clear();
    referenceCloud.reset();
    today.clear();
    todayLooks = 0;
    todayStartNs = 0;
    todayCloud.reset();
    todayVersion = searchedVersion = 0;
    searching = {};
    search.reset();
    searchedAtNs = 0;
    kept.reset();
    searchError.clear();
    setAlignment(std::nullopt);
  };

  while (!stop.stop_requested()) {
    std::shared_ptr<PhDepthSensor> depth;
    std::shared_ptr<PhPoseSensor> pose;
    std::shared_ptr<PhPointCloudSensor> reference, map;
    bool learnOwn = false, posed = false;
    float learnSeconds;
    std::string file, saveTo;
    PhRegistrationSettings seek;
    {
      std::lock_guard lock(mutex);
      if (auto *device = source.get())
        depth = device->find<PhDepthSensor>(sensor);
      if (auto *device = poseSource.get()) {
        pose = device->find<PhPoseSensor>(poseSensor);
        map = device->find<PhPointCloudSensor>(mapSensor);
      }
      if (auto *device = referenceSource.get())
        reference = device->find<PhPointCloudSensor>(referenceSensor);
      file = referenceSource.get() ? std::string() : referenceFile;
      saveTo = referenceFile;
      learnOwn = !referenceSource.get() && file.empty();
      posed = poseSource.get() != nullptr;
      learnSeconds = learnTime;
      const float voxel = detector.options.voxelSize;
      detector.options = options;
      today.options = options;
      // Another voxel size is another reference.
      if (voxel != options.voxelSize && detector.hasReference())
        retake = true;
      seek.method = alignMethod;
      seek.voxel = options.voxelSize;
      // A map learnt from the camera is in its axes, as tilted as it is.
      seek.upright = upright && map;
    }
    if (depth != from) {
      from = depth;
      seen = 0;
    }
    // A file's reference given up for a source's (or none) is another one.
    if (retake.exchange(false) || (fromFile && file.empty()))
      forget();
    if (saveAsked.exchange(false)) {
      std::string error;
      if (saveTo.empty())
        owner->status().report(
            PhDiagnostic::warning("Say which file to save the reference to."));
      else if (!detector.hasReference())
        owner->status().report(
            PhDiagnostic::warning("There is no reference to save yet."));
      else if (PhWritePointCloud(saveTo, *cloudOf(detector.reference()),
                                 &error))
        PH_LOG_INFO("{}: saved the reference, {} points, to {}.",
                    owner->getName(), detector.reference().size(), saveTo);
      else
        owner->status().report(PhDiagnostic::error(error));
    }
    if (!depth) {
      owner->status().report(PhDiagnostic::info("Choose a depth camera."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }
    // A reference source's cloud, taken as soon as there is one.
    if (!detector.hasReference() && reference)
      if (const auto latest = reference->latest();
          latest && latest->points && latest->points->getPointCount() > 0) {
        detector.setReference(pointsOf(*latest->points));
        referencePoints = static_cast<int>(detector.reference().size());
      }
    // A file's, read once (again with Take Reference).
    if (!detector.hasReference() && !file.empty() && fileError.empty()) {
      PhPointCloud read;
      if (PhReadPointCloud(file, read, &fileError) &&
          read.getPointCount() > 0) {
        detector.setReference(pointsOf(read));
        referencePoints = static_cast<int>(detector.reference().size());
        referenceCloud = cloudOf(detector.reference());
        fromFile = true;
      } else if (fileError.empty()) {
        fileError = "The reference file has no points.";
      }
    }
    if (!fileError.empty()) {
      owner->status().report(PhDiagnostic::error(fileError));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }

    // A search that has finished: kept when it found the reference, and,
    // with one kept, when it says the same or is surer.
    if (search) {
      std::lock_guard lock(search->mutex);
      if (search->done) {
        searchError = search->ok ? std::string() : search->error;
        if (search->ok && search->found.found &&
            (!kept || near(kept->transform, search->found.transform) ||
             search->found.fitness > kept->fitness + 0.05f)) {
          kept = search->found;
          setAlignment(kept);
          PH_LOG_INFO("{}: found the reference in today's map (fitness "
                      "{:.2f}, {:.1f} cm apart).",
                      owner->getName(), kept->fitness, kept->rmse * 100.0f);
        }
        search.reset();
      }
    }
    if (fromFile) {
      // Today's map: the pose source's when it has one.
      if (map)
        if (const auto latest = map->latest();
            latest && latest->points && latest->points->getPointCount() > 0 &&
            latest->points != todayCloud) {
          todayCloud = latest->points;
          ++todayVersion;
        }
      const int64_t now =
          std::chrono::steady_clock::now().time_since_epoch().count();
      if (!search && todayCloud &&
          todayCloud->getPointCount() >= kFewestToAlign &&
          todayVersion != searchedVersion &&
          now - searchedAtNs >= (kept ? kRefindNs : kSeekNs)) {
        searchedVersion = todayVersion;
        searchedAtNs = now;
        search = std::make_shared<Search>();
        searching = std::jthread([found = search, source = todayCloud,
                                  target = referenceCloud,
                                  seek](std::stop_token halt) {
          // Maps thinned to a voxel are compared at three and five
          // times it (at one, each point's neighbourhood is too thin to
          // tell a place by), and the two must agree: one alone is
          // often the room's symmetry -- a quarter turn off -- with a
          // fitness that passes.
          PhRegistration registration, coarser;
          std::string error;
          PhRegistrationSettings at = seek;
          at.voxel = 3.0f * seek.voxel;
          bool ok = phAlignPointClouds(*source, *target, at, halt, registration,
                                       error);
          if (ok && registration.found) {
            at.voxel = 5.0f * seek.voxel;
            ok = phAlignPointClouds(*source, *target, at, halt, coarser, error);
            registration.found = coarser.found && near(registration.transform,
                                                       coarser.transform);
          }
          std::lock_guard lock(found->mutex);
          found->ok = ok;
          found->found = registration;
          found->error = std::move(error);
          found->done = true;
        });
      }
    }

    const uint64_t count = depth->frameCount();
    const auto frame = depth->latest();
    if (count == seen || !frame || !frame->depth) {
      owner->waitWorker(stop, std::chrono::milliseconds(2));
      continue;
    }
    // Where the camera was when it took it: a SLAM's pose comes after the
    // frame it was worked out from.
    PhMatrix4f cameraToMap = PhMatrix4f::Identity();
    if (posed) {
      const auto latestPose = pose ? pose->latest() : nullptr;
      if (!latestPose ||
          latestPose->stamp.hostTimeNs < frame->stamp.hostTimeNs) {
        const int64_t now =
            std::chrono::steady_clock::now().time_since_epoch().count();
        if (!waitingSinceNs)
          waitingSinceNs = now;
        if (now - waitingSinceNs < kPoseWaitNs) {
          owner->waitWorker(stop, std::chrono::milliseconds(2));
          continue;
        }
        if (!latestPose) {
          owner->status().report(
              PhDiagnostic::warning("No pose: the camera's place is unknown."));
          seen = count;
          continue;
        }
      }
      cameraToMap = matrixOf(*phPoseAt(*pose, frame->stamp.hostTimeNs));
    }
    waitingSinceNs = 0;
    seen = count;

    if (!detector.hasReference()) {
      if (!learnOwn) {
        owner->status().report(
            PhDiagnostic::info("Waiting for the reference's points."));
        owner->setStreaming(false);
        continue;
      }
      if (!learnStartNs)
        learnStartNs = frame->stamp.hostTimeNs;
      detector.learn(*frame->depth, frame->intrinsics, cameraToMap);
      ++looks;
      const double learnt = (frame->stamp.hostTimeNs - learnStartNs) * 1e-9;
      if (learnt < learnSeconds) {
        owner->status().report(PhDiagnostic::info(
            std::format("Learning the reference: {:.1f} s", learnt)));
        continue;
      }
      // A voxel in a third of the looks is there; less is noise.
      detector.finishLearning(std::max(looks / 3, 1u));
      looks = 0;
      referencePoints = static_cast<int>(detector.reference().size());
      continue;
    }

    if (fromFile && !kept) {
      // With no map from the pose source, today's is learnt from the camera
      // as a reference would be, once.
      if (!map && !todayCloud) {
        if (!todayStartNs)
          todayStartNs = frame->stamp.hostTimeNs;
        today.learn(*frame->depth, frame->intrinsics, cameraToMap);
        ++todayLooks;
        if ((frame->stamp.hostTimeNs - todayStartNs) * 1e-9 >= learnSeconds) {
          today.finishLearning(std::max(todayLooks / 3, 1u));
          todayCloud = cloudOf(today.reference());
          today.clear();
          ++todayVersion;
        }
      }
      owner->setStreaming(false);
      if (!searchError.empty())
        owner->status().report(PhDiagnostic::error(searchError));
      else
        owner->status().report(PhDiagnostic::info(
            std::format("Looking for the reference in today's map ({} points).",
                        todayCloud ? todayCloud->getPointCount() : 0u)));
      continue;
    }

    const Eigen::Matrix4f cameraToReference =
        mapToReference.toEigen() * cameraToMap.toEigen();
    detector.observe(*frame->depth, frame->intrinsics,
                     PhMatrix4f(cameraToReference));
    if (detector.version() != published) {
      published = detector.version();
      publish(frame->stamp);
    }
    owner->setStreaming(true);
    owner->status().report(PhDiagnostic::ok(
        std::format("Comparing with {} points: {} added, {} removed.",
                    detector.reference().size(), detector.added().size(),
                    detector.removed().size())));
  }
  owner->setStreaming(false);
}

PhChangeDetectorResource::PhChangeDetectorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // In the map's frame, scene axes.
  _impl->changes->setToDevice(phSensorOpticalToScene());
  _impl->objects->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->changes, _impl->objects});
}

PhChangeDetectorResource::~PhChangeDetectorResource() { stopWorker(); }

void PhChangeDetectorResource::onEnable() {
  startWorker(
      "Change Detector", [this](std::stop_token stop) { _impl->run(stop); },
      PhThread::Priority::Normal);
}

void PhChangeDetectorResource::onDisable() { stopWorker(); }

void PhChangeDetectorResource::takeReference() { _impl->retake = true; }

int PhChangeDetectorResource::getReferencePoints() const {
  return _impl->referencePoints.load();
}

void PhChangeDetectorResource::saveReference() { _impl->saveAsked = true; }

bool PhChangeDetectorResource::isAligned() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->aligned || _impl->referenceSource.get() ||
         _impl->referenceFile.empty();
}

float PhChangeDetectorResource::getAlignFitness() const {
  return _impl->alignFitness.load();
}

PhMatrix4f PhChangeDetectorResource::getMapToReference() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->mapToReference;
}

const std::string &PhChangeDetectorResource::getReferenceFile() const {
  return _impl->referenceFile;
}

void PhChangeDetectorResource::setReferenceFile(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->referenceFile == path)
      return;
    _impl->referenceFile = path;
  }
  // Another file is another reference (one taken from a source stays).
  if (!getReferenceSource().get())
    _impl->retake = true;
  notifyPropertyChanged("referenceFile");
}

const std::string &PhChangeDetectorResource::getAlignMethod() const {
  return _impl->alignMethod;
}

void PhChangeDetectorResource::setAlignMethod(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->alignMethod = name;
  }
  notifyPropertyChanged("alignMethod");
}

std::string PhChangeDetectorResource::getAlignMethodListStr() const {
  std::string out;
  for (const std::string &name : phRegistrationMethodNames())
    out += (out.empty() ? "" : "\n") + name;
  return out;
}

bool PhChangeDetectorResource::getUpright() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->upright;
}

void PhChangeDetectorResource::setUpright(bool upright) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->upright = upright;
  }
  notifyPropertyChanged("upright");
}

#define PH_CHANGE_REF(Name, member, property)                                  \
  PhRef<PhSensorSourceResource> PhChangeDetectorResource::get##Name() const {  \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member.shared();                                             \
  }                                                                            \
  void PhChangeDetectorResource::set##Name(                                    \
      PhRef<PhSensorSourceResource> given) {                                   \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = given.get() == this ? nullptr : given.shared();          \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_CHANGE_REF(Source, source, "source")
PH_CHANGE_REF(PoseSource, poseSource, "poseSource")
PH_CHANGE_REF(ReferenceSource, referenceSource, "referenceSource")
#undef PH_CHANGE_REF

#define PH_CHANGE_TEXT(Name, member, property, kind, from)                     \
  const std::string &PhChangeDetectorResource::get##Name() const {             \
    return _impl->member;                                                      \
  }                                                                            \
  void PhChangeDetectorResource::set##Name(const std::string &given) {         \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = given;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }                                                                            \
  std::string PhChangeDetectorResource::get##Name##ListStr() const {           \
    std::lock_guard lock(_impl->mutex);                                        \
    auto *device = _impl->from.get();                                          \
    return device ? device->getSensorListStr(kind) : std::string();            \
  }
PH_CHANGE_TEXT(Sensor, sensor, "sensor", PhDepthFrame::kKind, source)
PH_CHANGE_TEXT(PoseSensor, poseSensor, "poseSensor", PhPoseFrame::kKind,
               poseSource)
PH_CHANGE_TEXT(ReferenceSensor, referenceSensor, "referenceSensor",
               PhPointCloudFrame::kKind, referenceSource)
PH_CHANGE_TEXT(MapSensor, mapSensor, "mapSensor", PhPointCloudFrame::kKind,
               poseSource)
#undef PH_CHANGE_TEXT

#define PH_CHANGE_VALUE(Type, Name, member, property, value)                   \
  Type PhChangeDetectorResource::get##Name() const {                           \
    std::lock_guard lock(_impl->mutex);                                        \
    return static_cast<Type>(_impl->member);                                   \
  }                                                                            \
  void PhChangeDetectorResource::set##Name(Type given) {                       \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_CHANGE_VALUE(float, LearnTime, learnTime, "learnTime", std::max(given, 0.1f))
PH_CHANGE_VALUE(float, VoxelSize, options.voxelSize, "voxelSize",
                std::max(given, 0.01f))
PH_CHANGE_VALUE(float, Margin, options.margin, "margin", std::max(given, 0.0f))
PH_CHANGE_VALUE(float, MarginPerMetre, options.marginPerMetre, "marginPerMetre",
                std::max(given, 0.0f))
PH_CHANGE_VALUE(int, Stride, options.stride, "stride", std::clamp(given, 1, 16))
PH_CHANGE_VALUE(float, Farthest, options.farthest, "farthest",
                std::max(given, 0.0f))
PH_CHANGE_VALUE(int, Confirm, options.confirm, "confirm",
                std::clamp(given, 1, 1000))
PH_CHANGE_VALUE(int, MinVoxels, options.minVoxels, "minVoxels",
                static_cast<uint32_t>(std::max(given, 1)))
#undef PH_CHANGE_VALUE

#define PH_CHANGE_PROPERTY(name, Name)                                         \
  property(name, &PhChangeDetectorResource::get##Name,                         \
           &PhChangeDetectorResource::set##Name)
#define PH_CHANGE_TEXT_PROPERTY(name, Name)                                    \
  property(                                                                    \
      name, [](const PhChangeDetectorResource &r) { return r.get##Name(); },   \
      [](PhChangeDetectorResource &r, const std::string &v) {                  \
        r.set##Name(v);                                                        \
      })

PH_REGISTRATION {
  PhType<PhChangeDetectorResource>("ChangeDetectorResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "replace")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Change Detector"))
      .type_meta(PhMeta::Description,
                 "What changed in a place since it was mapped: what a depth "
                 "camera sees now held up to a reference map, as added and "
                 "removed points and things.")
      .method("getSensorListStr", &PhChangeDetectorResource::getSensorListStr)
      .method("getPoseSensorListStr",
              &PhChangeDetectorResource::getPoseSensorListStr)
      .method("getReferenceSensorListStr",
              &PhChangeDetectorResource::getReferenceSensorListStr)
      .method("takeReference", &PhChangeDetectorResource::takeReference)
      .meta(PhMeta::AssetAction, "Take Reference")
      .meta(PhMeta::Description,
            "Take the reference now: the reference source's points as they "
            "are, or learn it again from the camera. What was found against "
            "the old one is forgotten.")
      .PH_CHANGE_PROPERTY("source", Source)
      .meta(PhMeta::Description, "The depth camera that looks.")
      .PH_CHANGE_TEXT_PROPERTY("sensor", Sensor)
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of the source's depth sensors, by name. Empty is its first.")
      .PH_CHANGE_PROPERTY("poseSource", PoseSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the camera is: a device with a Pose sensor in the map's "
            "frame, such as a SLAM. Empty: the camera stands still.")
      .PH_CHANGE_TEXT_PROPERTY("poseSensor", PoseSensor)
      .meta("options_method", "getPoseSensorListStr")
      .meta(PhMeta::Description,
            "Which of its Pose sensors, by name. Empty is its first.")
      .PH_CHANGE_PROPERTY("referenceSource", ReferenceSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "What the camera's view is held up to: a device with a point "
            "cloud of the map, such as a SLAM's Map. Empty: learnt from the "
            "camera for the first seconds.")
      .PH_CHANGE_TEXT_PROPERTY("referenceSensor", ReferenceSensor)
      .meta("options_method", "getReferenceSensorListStr")
      .meta(PhMeta::Description,
            "Which of its point cloud sensors, by name. Empty is its first.")
      .PH_CHANGE_TEXT_PROPERTY("referenceFile", ReferenceFile)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Point clouds (*.ply *.pcd)")
      .meta(PhMeta::Description,
            "A reference saved before with Save Reference (or any .ply / "
            ".pcd of the place, in metres with y up), used when there is no "
            "reference source. It was made in another map, so it is first "
            "found in today's by its shapes.")
      .method("saveReference", &PhChangeDetectorResource::saveReference)
      .meta(PhMeta::AssetAction, "Save Reference")
      .meta(PhMeta::Description,
            "Write the reference as it is now to the reference file, to "
            "compare with on another day.")
      .PH_CHANGE_TEXT_PROPERTY("mapSensor", MapSensor)
      .meta("options_method", "getMapSensorListStr")
      .meta(PhMeta::Description,
            "Which of the pose source's point cloud sensors is today's map, "
            "in which a reference file is found. Empty is its first; with "
            "none, today's is learnt from the camera.")
      .method("getMapSensorListStr",
              &PhChangeDetectorResource::getMapSensorListStr)
      .PH_CHANGE_TEXT_PROPERTY("alignMethod", AlignMethod)
      .meta(PhMeta::ProviderKind, "registration")
      .meta("options_method", "getAlignMethodListStr")
      .meta(PhMeta::Description,
            "The way a reference file is found in today's map. Empty is the "
            "first there is.")
      .method("getAlignMethodListStr",
              &PhChangeDetectorResource::getAlignMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .PH_CHANGE_PROPERTY("upright", Upright)
      .meta(PhMeta::Description,
            "Both maps have y up (a SLAM with an IMU makes one so): only a "
            "turn about y is looked for, and a match that tilts is not "
            "believed. Only for today's map from the pose source: one learnt "
            "from the camera is as tilted as the camera.")
      .PH_CHANGE_PROPERTY("learnTime", LearnTime)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "With no reference source: for how long the camera's own frames "
            "make the reference. Nothing that will change should be there "
            "then.")
      .PH_CHANGE_PROPERTY("voxelSize", VoxelSize)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "The reference's voxel side, metres: a SLAM map's resolution.")
      .PH_CHANGE_PROPERTY("margin", Margin)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Nearer or farther than the reference by more than this (metres) "
            "is a change.")
      .PH_CHANGE_PROPERTY("marginPerMetre", MarginPerMetre)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.005f)
      .meta(PhMeta::Description,
            "And by this much more for each metre away: a depth camera's "
            "error grows with distance.")
      .PH_CHANGE_PROPERTY("stride", Stride)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "Every stride-th depth pixel each way.")
      .PH_CHANGE_PROPERTY("farthest", Farthest)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Depth farther than this (metres) is not looked at. 0 looks at "
            "all.")
      .PH_CHANGE_PROPERTY("confirm", Confirm)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Looks a change must be seen in before it counts.")
      .PH_CHANGE_PROPERTY("minVoxels", MinVoxels)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "An added or removed thing of fewer voxels is noise.")
      .readonly_property("referencePoints",
                         &PhChangeDetectorResource::getReferencePoints)
      .meta(PhMeta::Description,
            "Points in the reference; 0 while there is none.")
      .readonly_property("aligned", &PhChangeDetectorResource::isAligned)
      .meta(PhMeta::Description,
            "Whether the reference file has been found in today's map "
            "(always true for a reference of today's).")
      .readonly_property("alignFitness",
                         &PhChangeDetectorResource::getAlignFitness)
      .meta(PhMeta::Description,
            "How well it was found: the share of today's map that lies on "
            "it, 0..1.")
      .readonly_property("mapToReference",
                         &PhChangeDetectorResource::getMapToReference)
      .meta(PhMeta::Description,
            "Today's map -> the reference file's: where it was found.");
}
