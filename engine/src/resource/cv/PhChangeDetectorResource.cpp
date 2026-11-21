#include "resource/cv/PhChangeDetectorResource.hpp"

#include "core/PhPointCloud.hpp"
#include "cv/PhMapChanges.hpp"
#include "cv/PhObjects3d.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>

namespace {

// How long a depth frame waits for the pose of when it was taken.
constexpr int64_t kPoseWaitNs = 500'000'000;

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

} // namespace

struct PhChangeDetectorResource::Impl {
  PhChangeDetectorResource *owner = nullptr;
  std::shared_ptr<PhPointCloudSensor> changes =
      std::make_shared<PhPointCloudSensor>("Changes");
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> source, poseSource, referenceSource;
  std::string sensor, poseSensor, referenceSensor;
  float learnTime = 2.0f;
  PhMapChangeOptions options;
  std::atomic<bool> retake{false};
  std::atomic<int> referencePoints{0};

  void run(std::stop_token stop);
};

void PhChangeDetectorResource::Impl::run(std::stop_token stop) {
  PhMapChangeDetector detector;
  PhStandingObjects standing;
  uint64_t seen = 0, published = 0;
  int64_t learnStartNs = 0, waitingSinceNs = 0;
  uint32_t looks = 0;
  std::shared_ptr<PhDepthSensor> from;

  const auto publish = [&](const PhSensorStamp &stamp) {
    std::vector<PhPointCloud::Point> points;
    for (const PhVector3f &p : detector.added())
      points.push_back({p, PhColor(0.2f, 0.9f, 0.3f), 0.0f});
    for (const PhVector3f &p : detector.removed())
      points.push_back({p, PhColor(0.95f, 0.2f, 0.2f), 1.0f});
    auto cloud = std::make_shared<PhPointCloud>();
    cloud->setPoints(points);
    changes->publish(PhPointCloudFrame{stamp, std::move(cloud), 0.0f, 0.0f});
    PhObjectFrame frame;
    frame.stamp = stamp;
    frame.objects = standing.update(detector.things(), kNames);
    objects->publish(std::move(frame));
  };

  while (!stop.stop_requested()) {
    std::shared_ptr<PhDepthSensor> depth;
    std::shared_ptr<PhPoseSensor> pose;
    std::shared_ptr<PhPointCloudSensor> reference;
    bool learnOwn = false, posed = false;
    float learnSeconds;
    {
      std::lock_guard lock(mutex);
      if (auto *device = source.get())
        depth = device->find<PhDepthSensor>(sensor);
      if (auto *device = poseSource.get())
        pose = device->find<PhPoseSensor>(poseSensor);
      if (auto *device = referenceSource.get())
        reference = device->find<PhPointCloudSensor>(referenceSensor);
      learnOwn = !referenceSource.get();
      posed = poseSource.get() != nullptr;
      learnSeconds = learnTime;
      const float voxel = detector.options.voxelSize;
      detector.options = options;
      // Another voxel size is another reference.
      if (voxel != options.voxelSize && detector.hasReference())
        retake = true;
    }
    if (depth != from) {
      from = depth;
      seen = 0;
    }
    if (retake.exchange(false)) {
      detector.clear();
      standing.clear();
      learnStartNs = 0;
      looks = 0;
      referencePoints = 0;
      published = 0;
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
        std::vector<PhVector3f> points(latest->points->getPointCount());
        for (uint32_t i = 0; i < points.size(); ++i)
          latest->points->readPosition(i, points[i]);
        detector.setReference(std::move(points));
        referencePoints = static_cast<int>(detector.reference().size());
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

    detector.observe(*frame->depth, frame->intrinsics, cameraToMap);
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
            "Points in the reference; 0 while there is none.");
}
