#include "PhCvMarkersNode.hpp"

#include <calibration/PhCalibrationProvider.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhImagePainter.hpp>
#include <core/PhObjectMeta.hpp>
#include <device/sensor/PhSensor.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhQuaternion.hpp>
#include <ml/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/calibration/PhLensChoice.hpp>
#include "PhCvCalibration.hpp"

#include <algorithm>
#include <numbers>
#include <optional>

namespace {

constexpr int64_t kColumns = 5;
constexpr int64_t kPoseColumns = 6;

struct Pose {
  PhVector3f position = PhVector3f::Zero();
  PhVector3f rotation = PhVector3f::Zero(); // degrees
};

// What a look at a picture depends on: the same again finds the same again.
struct Look {
  std::shared_ptr<const PhImage> picture;
  PhCvMarkerSet set = PhCvMarkerSet::Aruco4x4_50;
  bool inverted = false;
  PhCameraIntrinsics lens;
  float markerSize = 0.0f;

  bool operator==(const Look &) const = default;
};

PhVariant tensorOf(const std::vector<float> &values, int64_t columns) {
  if (values.empty())
    return {};
  const auto rows = static_cast<int64_t>(values.size()) / columns;
  return PhVariant(PhTensor::fromFloats({rows, columns}, values.data()));
}

// Where a marker is, in the axes of a node that is the camera.
std::optional<Pose> poseOf(PhCalibrationProvider &solver,
                           const PhCvMarker &marker,
                           const PhCameraIntrinsics &lens, float size) {
  const float h = 0.5f * size;
  PhCalibrationView view;
  view.objectPoints = {PhVector3f(-h, -h, 0.0f), PhVector3f(h, -h, 0.0f),
                       PhVector3f(h, h, 0.0f), PhVector3f(-h, h, 0.0f)};
  view.imagePoints.assign(marker.quad.corners.begin(),
                          marker.quad.corners.end());
  const PhPoseSolution solution = solver.solvePose(lens, view);
  if (!solution.solved)
    return std::nullopt;
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f pose(mirror * solution.opticalFromObject * mirror);
  const Eigen::Matrix3f turn = pose.toEigen().block<3, 3>(0, 0);
  constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;
  return Pose{PhVector3f(pose(0, 3), pose(1, 3), pose(2, 3)),
              PhVector3f(PhQuaternionf(Eigen::Quaternionf(turn)).toEulerYXZ() *
                         kDegrees)};
}

PhVariant vec3(const PhVector3f &v) {
  return PhVariant(std::make_shared<PhVector3f>(v));
}

} // namespace

struct PhCvMarkersNode::Impl {
  PhCvMarkerSet set = PhCvMarkerSet::Aruco4x4_50;
  bool inverted = false;
  int marker = -1;
  float lostTime = 0.5f;
  float markerSize = 0.05f;
  PhRef<PhResource> lens;
  float zoom = 0.0f;
  float focus = 0.0f;

  // The job's.
  std::optional<Look> look;
  int64_t lookNs = 0;
  std::shared_ptr<PhCalibrationProvider> solver =
      phCreateCvCalibrationProvider();
  std::vector<PhCvMarker> markers;
  // One for each marker, or none at all without a lens.
  std::vector<std::optional<Pose>> poses;
  std::shared_ptr<PhImage> shown;

  std::string error;
  int chosen = -1; // the marker the outputs of one are of
  PhCvMarkerTracks tracks;
};

PhCvMarkersNode::PhCvMarkersNode() : _impl(std::make_unique<Impl>()) {
  setName("Find Markers");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addInput("camera", "cameraFrame");
  addOutput("markers", "tensor");
  addOutput("count", "number");
  addOutput("frame", "objectFrame");
  addOutput("image", "image");
  addOutput("found", "bool");
  addOutput("center", "vec2");
  addOutput("turn", "number");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("poses", "tensor");
  addOutput("outlines", "tensor");
  addOutput("outlineMarkers", "tensor");
  addOutput("error", "string");
  addOutput("id", "number");
  addExecOutput("appeared");
  addExecOutput("disappeared");
}

PhCvMarkersNode::~PhCvMarkersNode() {
  // The job reads what is about to go.
  onStop();
}

#define PH_MARKERS_FIELD(Type, Getter, Setter, member, name, limit)            \
  Type PhCvMarkersNode::Getter() const { return _impl->member; }               \
  void PhCvMarkersNode::Setter(Type value) {                                   \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_MARKERS_FIELD(PhCvMarkerSet, markerSet, setMarkerSet, set, "markerSet",
                 value)
PH_MARKERS_FIELD(bool, inverted, setInverted, inverted, "inverted", value)
PH_MARKERS_FIELD(int, marker, setMarker, marker, "marker", std::max(value, -1))
PH_MARKERS_FIELD(float, lostTime, setLostTime, lostTime, "lostTime",
                 std::max(value, 0.0f))
PH_MARKERS_FIELD(float, markerSize, setMarkerSize, markerSize, "markerSize",
                 std::max(value, 0.0001f))
PH_MARKERS_FIELD(float, zoom, setZoom, zoom, "zoom",
                 std::clamp(value, 0.0f, 1.0f))
PH_MARKERS_FIELD(float, focus, setFocus, focus, "focus",
                 std::clamp(value, 0.0f, 1.0f))
#undef PH_MARKERS_FIELD

PhRef<PhResource> PhCvMarkersNode::lens() const { return _impl->lens; }

void PhCvMarkersNode::setLens(PhRef<PhResource> lens) {
  if (_impl->lens.shared() == lens.shared())
    return;
  _impl->lens = std::move(lens);
  notifyPropertyChanged("lens");
}

std::string PhCvMarkersNode::lensOptions() const { return phLensOptions(); }

bool PhCvMarkersNode::readsRings() const {
  return phLensReadsRings(_impl->lens.get());
}

bool PhCvMarkersNode::needsGraphTick() const {
  return PhAsyncGraphNode::needsGraphTick() || _impl->tracks.isBusy();
}

bool PhCvMarkersNode::prepareJob() {
  Look look;
  look.set = _impl->set;
  look.inverted = _impl->inverted;
  look.markerSize = _impl->markerSize;
  look.picture = findInput("image")->value().getAs<PhImage>();
  const auto camera = findInput("camera")->value().getAs<PhCameraFrame>();
  if (camera && !look.picture)
    look.picture = camera->image;
  _impl->error.clear();
  if (_impl->lens.get())
    look.lens = phChosenLens(_impl->lens.get(), _impl->zoom, _impl->focus,
                             _impl->error);
  else if (camera)
    look.lens = camera->intrinsics;
  if (_impl->look == look)
    return false;
  _impl->look = std::move(look);
  _impl->lookNs = PhHostClock::now();
  return true;
}

void PhCvMarkersNode::runJob() {
  _impl->markers.clear();
  _impl->poses.clear();
  _impl->shown = nullptr;
  const Look &look = *_impl->look;
  if (!look.picture)
    return;
  _impl->markers = phCvFindMarkers(*look.picture, look.set, look.inverted);
  if (look.lens.isValid()) {
    const PhCameraIntrinsics lens =
        look.lens.resized(look.picture->width(), look.picture->height());
    for (const PhCvMarker &marker : _impl->markers)
      _impl->poses.push_back(
          poseOf(*_impl->solver, marker, lens, look.markerSize));
  }
  _impl->shown = PhImageOps::convert(*look.picture, PhPixelFormat::RGBA8);
  if (_impl->shown) {
    const PhImagePainter painter{_impl->shown->data(), _impl->shown->width(),
                                 _impl->shown->height()};
    for (const PhCvMarker &marker : _impl->markers)
      marker.quad.paint(painter);
  }
}

void PhCvMarkersNode::publishResult() {
  std::vector<float> rows, poses, corners, owners;
  for (size_t i = 0; i < _impl->markers.size(); ++i) {
    const PhCvMarker &marker = _impl->markers[i];
    const PhVector2f centre = marker.quad.centre();
    rows.insert(rows.end(),
                {static_cast<float>(marker.id), centre.x(), centre.y(),
                 marker.quad.size(), marker.quad.turn()});
    for (const PhVector2f &corner : marker.quad.corners)
      corners.insert(corners.end(), {corner.x(), corner.y()});
    owners.insert(owners.end(), 4, static_cast<float>(i));
    if (_impl->poses.empty())
      continue;
    const Pose pose = _impl->poses[i].value_or(Pose{});
    poses.insert(poses.end(),
                 {pose.position.x(), pose.position.y(), pose.position.z(),
                  pose.rotation.x(), pose.rotation.y(), pose.rotation.z()});
  }
  findOutput("markers")->setValue(tensorOf(rows, kColumns));
  findOutput("count")->setValue(static_cast<double>(_impl->markers.size()));
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  findOutput("poses")->setValue(tensorOf(poses, kPoseColumns));
  findOutput("outlines")->setValue(tensorOf(corners, 2));
  findOutput("outlineMarkers")
      ->setValue(owners.empty() ? PhVariant()
                                : PhVariant(PhTensor::fromFloats(
                                      {static_cast<int64_t>(owners.size())},
                                      owners.data())));
  _impl->tracks.see(_impl->markers, _impl->lookNs);
  findOutput("frame")->setValue(PhVariant(_impl->tracks.frame(_impl->lookNs)));
  _impl->chosen = -2; // another to choose from
}

void PhCvMarkersNode::onProcessTick() {
  findOutput("error")->setValue(_impl->error);
  // Its results are the job's while one runs.
  if (!isRunning() && _impl->chosen != _impl->marker) {
    _impl->chosen = _impl->marker;
    size_t best = _impl->markers.size();
    for (size_t i = 0; i < _impl->markers.size(); ++i)
      if ((_impl->marker < 0 || _impl->markers[i].id == _impl->marker) &&
          (best == _impl->markers.size() ||
           _impl->markers[i].quad.size() > _impl->markers[best].quad.size()))
        best = i;
    const bool found = best < _impl->markers.size();
    const bool placed =
        found && !_impl->poses.empty() && _impl->poses[best].has_value();
    findOutput("found")->setValue(found);
    findOutput("center")->setValue(
        found ? PhVariant(std::make_shared<PhVector2f>(
                    _impl->markers[best].quad.centre()))
              : PhVariant());
    findOutput("turn")->setValue(
        found ? static_cast<double>(_impl->markers[best].quad.turn()) : 0.0);
    findOutput("position")
        ->setValue(placed ? vec3(_impl->poses[best]->position) : PhVariant());
    findOutput("rotation")
        ->setValue(placed ? vec3(_impl->poses[best]->rotation) : PhVariant());
  }

  const int64_t now = PhHostClock::now();
  if (_impl->tracks.expire(now, static_cast<int64_t>(_impl->lostTime * 1e9)))
    findOutput("frame")->setValue(PhVariant(_impl->tracks.frame(now)));
  // One a step: `id` is one number.
  if (const auto news = _impl->tracks.takeNews()) {
    findOutput("id")->setValue(static_cast<double>(news->first));
    trigger(news->second ? "appeared" : "disappeared");
  }
}

void PhCvMarkersNode::onAsyncReset() {
  _impl->look.reset();
  _impl->tracks.clear();
}

PH_REGISTRATION {
  PhEnum<PhCvMarkerSet>("CvMarkerSet")
      .module("OpenCV")
      .value("Aruco4x4_50", PhCvMarkerSet::Aruco4x4_50)
      .value("Aruco4x4_100", PhCvMarkerSet::Aruco4x4_100)
      .value("Aruco4x4_250", PhCvMarkerSet::Aruco4x4_250)
      .value("Aruco4x4_1000", PhCvMarkerSet::Aruco4x4_1000)
      .value("Aruco5x5_50", PhCvMarkerSet::Aruco5x5_50)
      .value("Aruco5x5_100", PhCvMarkerSet::Aruco5x5_100)
      .value("Aruco5x5_250", PhCvMarkerSet::Aruco5x5_250)
      .value("Aruco5x5_1000", PhCvMarkerSet::Aruco5x5_1000)
      .value("Aruco6x6_50", PhCvMarkerSet::Aruco6x6_50)
      .value("Aruco6x6_100", PhCvMarkerSet::Aruco6x6_100)
      .value("Aruco6x6_250", PhCvMarkerSet::Aruco6x6_250)
      .value("Aruco6x6_1000", PhCvMarkerSet::Aruco6x6_1000)
      .value("Aruco7x7_50", PhCvMarkerSet::Aruco7x7_50)
      .value("Aruco7x7_100", PhCvMarkerSet::Aruco7x7_100)
      .value("Aruco7x7_250", PhCvMarkerSet::Aruco7x7_250)
      .value("Aruco7x7_1000", PhCvMarkerSet::Aruco7x7_1000)
      .value("ArucoOriginal", PhCvMarkerSet::ArucoOriginal)
      .value("AprilTag16h5", PhCvMarkerSet::AprilTag16h5)
      .value("AprilTag25h9", PhCvMarkerSet::AprilTag25h9)
      .value("AprilTag36h10", PhCvMarkerSet::AprilTag36h10)
      .value("AprilTag36h11", PhCvMarkerSet::AprilTag36h11)
      .value("ArucoMip36h12", PhCvMarkerSet::ArucoMip36h12);

  PhType<PhCvMarkersNode>("CvMarkersNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhAsyncGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Find Markers")
      .typeMeta(PhMeta::Description,
                "Printed markers (ArUco, AprilTag) in a picture: which, where "
                "and how turned, and where in space when the lens is known. "
                "Make Marker makes them.")
      .method("lensOptions", &PhCvMarkersNode::lensOptions)
      .meta(PhMeta::ReadOnly)
      .property("markerSet", &PhCvMarkersNode::markerSet,
                &PhCvMarkersNode::setMarkerSet)
      .meta(PhMeta::Description,
            "The set the markers are printed from: squares across, and how "
            "many ids there are. Fewer squares are read from further away; "
            "fewer ids are mixed up less.")
      .property("inverted", &PhCvMarkersNode::inverted,
                &PhCvMarkersNode::setInverted)
      .meta(PhMeta::Description, "Those printed white on black, too.")
      .property("marker", &PhCvMarkersNode::marker, &PhCvMarkersNode::setMarker)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Description,
            "The id that found, center, turn, position and rotation are of. "
            "-1: whichever is the largest.")
      .property("lostTime", &PhCvMarkersNode::lostTime,
                &PhCvMarkersNode::setLostTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds one that is not found any more still counts as there.")
      .property("markerSize", &PhCvMarkersNode::markerSize,
                &PhCvMarkersNode::setMarkerSize)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Description,
            "Metres along a side of the black square, as printed: position "
            "comes from it.")
      .property("lens", &PhCvMarkersNode::lens, &PhCvMarkersNode::setLens)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "lensOptions")
      .meta(PhMeta::Description,
            "The camera's lens, for position and rotation: a Lens Calibrator's "
            "answer, or a Lens read at its rings. Not needed with a Camera "
            "Sensor's frame in camera.")
      .property("zoom", &PhCvMarkersNode::zoom, &PhCvMarkersNode::setZoom)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .property("focus", &PhCvMarkersNode::focus, &PhCvMarkersNode::setFocus)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .readOnlyProperty("readsRings", &PhCvMarkersNode::readsRings)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false);
}
