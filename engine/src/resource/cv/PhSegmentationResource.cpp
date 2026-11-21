#include "resource/cv/PhSegmentationResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhString.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhObjectTracking.hpp"
#include "cv/PhObjects3d.hpp"
#include "cv/PhSegmentation.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <unordered_map>

namespace {

std::vector<std::string> classList(const std::string &classes) {
  std::vector<std::string> names;
  for (const auto part : PhString::split(classes, ','))
    if (const auto name = PhString::trim(part); !name.empty())
      names.push_back(PhString::toLower(name));
  return names;
}

// The turn that takes `up` (the camera's scene axes) to +y, keeping where the
// camera looks as near as it can.
PhMatrix4f levelling(const Eigen::Vector3f &up) {
  PhMatrix4f m = PhMatrix4f::Identity();
  if (up.norm() < 1e-6f)
    return m;
  const Eigen::Matrix3f turn = Eigen::Quaternionf::FromTwoVectors(
                                   up.normalized(), Eigen::Vector3f::UnitY())
                                   .toRotationMatrix();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      m(r, c) = turn(r, c);
  return m;
}

} // namespace

struct PhSegmentationResource::Impl {
  PhSegmentationResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> picture =
      std::make_shared<PhCameraSensor>("Picture");
  std::shared_ptr<PhCameraSensor> labels =
      std::make_shared<PhCameraSensor>("Labels");
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
  std::shared_ptr<PhPointCloudSensor> points =
      std::make_shared<PhPointCloudSensor>("Points");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> source;
  std::string sensor;
  PhRef<PhModelResource> model;
  float minScore = 0.5f;
  int minPixels = 64;
  std::string classes;
  int inputSize = 0;
  PhObjects3dOptions options;
  float farthest = 5.0f;
  int stride = 2;
  bool useImu = true;
  float tilt = 0.0f;
  std::atomic<float> rate{0.0f};

  void run(std::stop_token stop);
};

void PhSegmentationResource::Impl::run(std::stop_token stop) {
  std::unique_ptr<PhSegmenter> segmenter;
  std::string loadedPath;
  PhObjectTracker tracker;
  // What each tracked thing was last seen as, for the frames it is not.
  std::unordered_map<int, PhTrackedObject> last;
  std::shared_ptr<PhSensor> from;
  uint64_t seen = 0, imuSeen = 0;
  int64_t lastTime = 0;
  Eigen::Vector3f gravity = Eigen::Vector3f::Zero();

  while (!stop.stop_requested()) {
    std::shared_ptr<PhDepthSensor> depth;
    std::shared_ptr<PhCameraSensor> camera;
    std::shared_ptr<PhImuSensor> imu;
    std::shared_ptr<PhModelResource> modelNow;
    float minScoreNow, farthestNow, tiltNow;
    int minPixelsNow, inputSizeNow, strideNow;
    std::vector<std::string> keep;
    PhObjects3dOptions optionsNow;
    {
      std::lock_guard lock(mutex);
      if (auto *device = source.get()) {
        depth = device->find<PhDepthSensor>(sensor);
        if (!depth)
          camera = device->find<PhCameraSensor>(sensor);
        if (useImu)
          imu = device->find<PhImuSensor>();
      }
      modelNow = model.shared();
      minScoreNow = minScore;
      minPixelsNow = minPixels;
      keep = classList(classes);
      inputSizeNow = inputSize;
      optionsNow = options;
      farthestNow = farthest;
      strideNow = stride;
      tiltNow = tilt;
    }
    const std::shared_ptr<PhSensor> input =
        depth ? std::static_pointer_cast<PhSensor>(depth)
              : std::static_pointer_cast<PhSensor>(camera);
    if (input != from) {
      // Another camera: nothing of the last one's carries over.
      from = input;
      tracker.reset();
      last.clear();
      seen = 0;
      imuSeen = imu ? imu->frameCount() : 0;
      gravity.setZero();
      lastTime = 0;
    }
    if (!input) {
      owner->status().report(
          PhDiagnostic::info("Choose a camera or a depth camera."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }
    // Gravity: the accelerometer, slowly, so a step or a turn does not tip
    // the level.
    if (imu) {
      for (const auto &reading : imu->since(imuSeen))
        if (reading->hasAccel) {
          const Eigen::Vector3f a = reading->accel.toEigen();
          gravity = gravity.isZero()
                        ? a
                        : Eigen::Vector3f(0.95f * gravity + 0.05f * a);
        }
      imuSeen = imu->frameCount();
    }
    const uint64_t count = input->frameCount();
    if (count == seen) {
      owner->waitWorker(stop, std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    std::shared_ptr<const PhImage> image, depthImage;
    PhCameraIntrinsics intrinsics;
    PhSensorStamp stamp;
    if (depth) {
      const auto frame = depth->latest();
      if (!frame)
        continue;
      image = frame->color;
      depthImage = frame->depth;
      intrinsics = frame->intrinsics;
      stamp = frame->stamp;
    } else {
      const auto frame = camera->latest();
      if (!frame)
        continue;
      image = frame->image;
      intrinsics = frame->intrinsics;
      stamp = frame->stamp;
    }
    const auto began = std::chrono::steady_clock::now();

    // The model, opened again when another is chosen.
    const std::string path = modelNow ? modelNow->path() : std::string();
    if (path != loadedPath) {
      loadedPath = path;
      segmenter.reset();
      if (!path.empty())
        if (auto session = modelNow->openWorkerSession())
          segmenter = std::make_unique<PhSegmenter>(std::move(session));
    }
    if (!path.empty() && (!segmenter || !segmenter->isValid())) {
      owner->status().report(PhDiagnostic::error(
          segmenter ? segmenter->problem()
                    : "The model does not load (an ML backend such as ONNX "
                      "Runtime may be off)."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(200));
      continue;
    }
    std::optional<PhSegmentation> segmentation;
    if (segmenter && image) {
      segmenter->setClassNames(modelNow->classNameList());
      segmenter->setInputSize(inputSizeNow);
      segmentation = segmenter->segment(*image, minScoreNow,
                                        static_cast<uint32_t>(minPixelsNow));
      phKeepClasses(*segmentation, keep, segmenter->classNames());
    }
    if (image) {
      picture->publish(PhCameraFrame{
          stamp,
          segmentation ? std::shared_ptr<const PhImage>(phPaintSegments(
                             *image, *segmentation, segmenter->classNames()))
                       : image,
          intrinsics});
      if (segmentation)
        labels->publish(
            PhCameraFrame{stamp, phSegmentLabels(*segmentation), intrinsics});
    }

    if (depthImage) {
      // Up in the camera's scene axes: from the IMU (in its own frame, then
      // the depth's optical one, then y flipped), else from the tilt.
      Eigen::Vector3f up;
      if (!gravity.isZero()) {
        const Eigen::Matrix4f imuToOptical =
            (depth->toDevice().inverse() * imu->toDevice()).toEigen();
        const Eigen::Vector3f g = imuToOptical.block<3, 3>(0, 0) * gravity;
        up = Eigen::Vector3f(g.x(), -g.y(), g.z());
      } else {
        const float t = tiltNow * std::numbers::pi_v<float> / 180.0f;
        up = Eigen::Vector3f(0.0f, std::cos(t), std::sin(t));
      }
      const PhMatrix4f cameraToLevel = levelling(up);
      const PhSegmentation *seg =
          segmentation && segmentation->width > 0 ? &*segmentation : nullptr;
      const PhDepthPoints seen = phDepthPoints(
          *depthImage, intrinsics, cameraToLevel, strideNow, farthestNow, seg);
      const auto floor = phFloorPlane(seen.points);
      const bool apart =
          segmenter && segmenter->kind() == PhSegmenterKind::Semantic;
      const std::vector<PhObject3d> things =
          phFindObjects3d(seen, seg, apart, floor, optionsNow);

      // Followed from above, as the floor trackers follow theirs.
      std::vector<PhPointGroup> groups;
      groups.reserve(things.size());
      for (const PhObject3d &thing : things) {
        PhPointGroup group;
        group.centre = PhVector2f(thing.centre.x(), thing.centre.z());
        const float reach = 0.5f * std::hypot(thing.size.x(), thing.size.z());
        group.min = group.centre - PhVector2f(reach, reach);
        group.max = group.centre + PhVector2f(reach, reach);
        group.points = static_cast<int>(thing.points.size());
        group.height = thing.size.y();
        groups.push_back(group);
      }
      const float dt =
          lastTime && stamp.hostTimeNs > lastTime
              ? static_cast<float>(stamp.hostTimeNs - lastTime) * 1e-9f
              : 1.0f / 30.0f;
      lastTime = stamp.hostTimeNs;
      tracker.update(groups, dt);
      const std::vector<int> &ids = tracker.groupIds();
      const std::vector<std::string> names =
          segmenter ? segmenter->classNames() : std::vector<std::string>();
      for (size_t i = 0; i < things.size() && i < ids.size(); ++i) {
        if (!ids[i])
          continue;
        const PhObject3d &thing = things[i];
        PhTrackedObject &object = last[ids[i]];
        object.label =
            thing.label >= 0 ? phClassName(names, thing.label) : std::string();
        object.score = thing.score;
        object.yaw = thing.yaw;
        object.width = thing.size.x();
        object.height = thing.size.y();
        object.depth = thing.size.z();
        // Where it stands: the bottom of its box.
        object.position = PhVector3f(thing.centre.x(),
                                     thing.centre.y() - 0.5f * thing.size.y(),
                                     thing.centre.z());
      }
      PhObjectFrame frame;
      frame.stamp = stamp;
      for (const PhTrackedObject &tracked : tracker.objects()) {
        PhTrackedObject object = tracked;
        if (const auto it = last.find(tracked.id); it != last.end()) {
          const PhTrackedObject &known = it->second;
          object.label = known.label;
          object.score = known.score;
          object.yaw = known.yaw;
          object.width = known.width;
          object.height = known.height;
          object.depth = known.depth;
          object.position = PhVector3f(tracked.position.x(), known.position.y(),
                                       tracked.position.z());
        }
        frame.objects.push_back(std::move(object));
      }
      std::erase_if(last, [&](const auto &entry) {
        return std::ranges::none_of(
                   tracker.objects(),
                   [&](const auto &o) { return o.id == entry.first; }) &&
               std::ranges::find(ids, entry.first) == ids.end();
      });

      // Named things in their class's colour, the rest each in its id's: how
      // the points came apart is what there is to see of them.
      std::vector<PhPointCloud::PackedPoint> packed;
      for (size_t i = 0; i < things.size(); ++i) {
        const PhObject3d &thing = things[i];
        const PhColor colour = phObjectLabelColour(
            thing.label >= 0
                ? phClassName(names, thing.label)
                : "#" + std::to_string(i < ids.size() ? ids[i] : 0));
        for (const PhVector3f &p : thing.points) {
          PhPointCloud::PackedPoint point;
          point.position = p;
          point.color[0] = PhColor::floatToByte(colour.r);
          point.color[1] = PhColor::floatToByte(colour.g);
          point.color[2] = PhColor::floatToByte(colour.b);
          point.intensity = static_cast<float>(thing.label);
          packed.push_back(point);
        }
      }
      auto cloud = std::make_shared<PhPointCloud>();
      PhByteArray bytes(packed.size() * sizeof(PhPointCloud::PackedPoint));
      std::memcpy(bytes.data(), packed.data(), bytes.size());
      cloud->setPackedPoints(std::move(bytes),
                             static_cast<uint32_t>(packed.size()));
      cloud->setTimestampNs(static_cast<uint64_t>(stamp.hostTimeNs));
      // The level frame, back into the camera's optical one.
      const PhMatrix4f levelToDevice = depth->toDevice() *
                                       phSensorOpticalToScene() *
                                       cameraToLevel.inverse();
      objects->setToDevice(levelToDevice);
      points->setToDevice(levelToDevice);
      objects->publish(std::move(frame));
      points->publish(
          PhPointCloudFrame{stamp, std::move(cloud), 0.0f, farthestNow});
    }

    const float seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - began)
            .count();
    if (seconds > 0.0f) {
      const float now = 1.0f / seconds;
      const float before = rate.load();
      rate.store(before > 0.0f ? 0.9f * before + 0.1f * now : now);
    }
    owner->setStreaming(true);
    owner->status().report(PhDiagnostic::ok(
        segmenter ? "Segmenting." : "Finding things (no model: no classes)."));
  }
  owner->setStreaming(false);
}

PhSegmentationResource::PhSegmentationResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->objects->setToDevice(phSensorOpticalToScene());
  _impl->points->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->picture, _impl->labels, _impl->objects, _impl->points});
}

PhSegmentationResource::~PhSegmentationResource() { stopWorker(); }

void PhSegmentationResource::onEnable() {
  startWorker(
      "Segmentation", [this](std::stop_token stop) { _impl->run(stop); },
      PhThread::Priority::Normal);
}

void PhSegmentationResource::onDisable() { stopWorker(); }

PhRef<PhSensorSourceResource> PhSegmentationResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->source.shared();
}

void PhSegmentationResource::setSource(PhRef<PhSensorSourceResource> source) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->source = source.get() == this ? nullptr : source.shared();
  }
  notifyPropertyChanged("source");
}

const std::string &PhSegmentationResource::getSensor() const {
  return _impl->sensor;
}

void PhSegmentationResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhSegmentationResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->source.get();
  if (!device)
    return {};
  std::string list = device->getSensorListStr(PhDepthFrame::kKind);
  const std::string cameras = device->getSensorListStr(PhCameraFrame::kKind);
  if (!list.empty() && !cameras.empty())
    list += '\n';
  return list + cameras;
}

PhRef<PhModelResource> PhSegmentationResource::getModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model.shared();
}

void PhSegmentationResource::setModel(PhRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->model = model.shared();
  }
  notifyPropertyChanged("model");
}

const std::string &PhSegmentationResource::getClasses() const {
  return _impl->classes;
}

void PhSegmentationResource::setClasses(const std::string &classes) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->classes = classes;
  }
  notifyPropertyChanged("classes");
}

float PhSegmentationResource::getRate() const { return _impl->rate.load(); }

#define PH_SEGMENTATION_VALUE(Type, Name, member, property, value)             \
  Type PhSegmentationResource::get##Name() const {                             \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhSegmentationResource::set##Name(Type given) {                         \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }

PH_SEGMENTATION_VALUE(float, MinScore, minScore, "minScore",
                      std::clamp(given, 0.0f, 1.0f))
PH_SEGMENTATION_VALUE(int, MinPixels, minPixels, "minPixels",
                      std::max(given, 1))
PH_SEGMENTATION_VALUE(int, InputSize, inputSize, "inputSize",
                      std::max(given, 0))
PH_SEGMENTATION_VALUE(bool, Unnamed, options.unnamed, "unnamed", given)
PH_SEGMENTATION_VALUE(float, JumpAngle, options.jumpAngle, "jumpAngle",
                      std::clamp(given, 0.5f, 45.0f))
PH_SEGMENTATION_VALUE(float, JoinDistance, options.joinDistance, "joinDistance",
                      std::max(given, 0.0f))
PH_SEGMENTATION_VALUE(float, Smallest, options.smallest, "smallest",
                      std::max(given, 0.0f))
PH_SEGMENTATION_VALUE(float, Largest, options.largest, "largest",
                      std::max(given, 0.0f))
PH_SEGMENTATION_VALUE(float, Farthest, farthest, "farthest",
                      std::max(given, 0.0f))
PH_SEGMENTATION_VALUE(int, Stride, stride, "stride", std::clamp(given, 1, 16))
PH_SEGMENTATION_VALUE(bool, UseImu, useImu, "useImu", given)
PH_SEGMENTATION_VALUE(float, Tilt, tilt, "tilt",
                      std::clamp(given, -90.0f, 90.0f))
#undef PH_SEGMENTATION_VALUE

int PhSegmentationResource::getMinPoints() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->options.minPoints);
}

void PhSegmentationResource::setMinPoints(int points) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->options.minPoints = static_cast<uint32_t>(std::max(points, 1));
  }
  notifyPropertyChanged("minPoints");
}

#define PH_SEGMENTATION_PROPERTY(name, Name)                                   \
  property(name, &PhSegmentationResource::get##Name,                           \
           &PhSegmentationResource::set##Name)

PH_REGISTRATION {
  PhType<PhSegmentationResource>("SegmentationResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "shapes")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Segmentation"))
      .type_meta(PhMeta::Description,
                 "What a camera sees, pixel by pixel (a segmentation model), "
                 "and from a depth camera the things standing there: each "
                 "with its class, its upright box and an id.")
      .method("getSensorListStr", &PhSegmentationResource::getSensorListStr)
      .PH_SEGMENTATION_PROPERTY("source", Source)
      .meta(PhMeta::Description,
            "The camera, or the depth camera (its depth with the colour "
            "registered to it), that is looked at.")
      .property(
          "sensor",
          [](const PhSegmentationResource &r) { return r.getSensor(); },
          [](PhSegmentationResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of the source's depth or camera sensors, by name. Empty is "
            "its first depth sensor, else its first camera.")
      .PH_SEGMENTATION_PROPERTY("model", Model)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The segmentation model (.onnx): an instance one as torchvision "
            "exports Mask R-CNN, or a semantic one (LRASPP, DeepLabV3, "
            "SegFormer). Empty finds things without classes.")
      .PH_SEGMENTATION_PROPERTY("minScore", MinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Less sure than this is left out: an instance's score, a "
            "semantic piece's mean probability.")
      .PH_SEGMENTATION_PROPERTY("minPixels", MinPixels)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "A semantic model's piece smaller than this many pixels is left "
            "out.")
      .property(
          "classes",
          [](const PhSegmentationResource &r) { return r.getClasses(); },
          [](PhSegmentationResource &r, const std::string &v) {
            r.setClasses(v);
          })
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"person, chair\"); "
            "empty keeps all.")
      .PH_SEGMENTATION_PROPERTY("inputSize", InputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "For a semantic model with its picture's size left free: the "
            "picture's longer side as it is given (0: 640).")
      .PH_SEGMENTATION_PROPERTY("unnamed", Unnamed)
      .meta(PhMeta::Description,
            "Also the things no segment names, as things of no class: what "
            "stands in the way, whatever it is.")
      .PH_SEGMENTATION_PROPERTY("jumpAngle", JumpAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.5f)
      .meta(PhMeta::Max, 45.0f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Two neighbouring readings are one thing unless the line between "
            "them is within this many degrees of the camera's ray: a jump to "
            "what is behind. Lower keeps surfaces seen at a slant whole; "
            "higher parts things that stand close.")
      .PH_SEGMENTATION_PROPERTY("joinDistance", JoinDistance)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Neighbouring readings nearer each other than this (metres) are "
            "one thing whatever the angle: the depth's own noise.")
      .PH_SEGMENTATION_PROPERTY("smallest", Smallest)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "A thing smaller than this every way (metres) is none.")
      .PH_SEGMENTATION_PROPERTY("minPoints", MinPoints)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "A thing of fewer points is none.")
      .PH_SEGMENTATION_PROPERTY("largest", Largest)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "A thing of no class wider or taller than this (metres) is a "
            "wall or the room's furniture and left out. 0 keeps all.")
      .PH_SEGMENTATION_PROPERTY("farthest", Farthest)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Depth further than this (metres) is not looked at: far readings "
            "are noise. 0 looks at all.")
      .PH_SEGMENTATION_PROPERTY("stride", Stride)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "Every stride-th pixel of the depth each way.")
      .PH_SEGMENTATION_PROPERTY("useImu", UseImu)
      .meta(PhMeta::Description,
            "Level by the camera's IMU (its accelerometer, slowly), when it "
            "has one.")
      .PH_SEGMENTATION_PROPERTY("tilt", Tilt)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, -90.0f)
      .meta(PhMeta::Max, 90.0f)
      .meta(PhMeta::Description,
            "Without an IMU: how many degrees the camera looks down.")
      .readonly_property("rate", &PhSegmentationResource::getRate)
      .meta(PhMeta::Description, "Pictures looked at a second.");
}
