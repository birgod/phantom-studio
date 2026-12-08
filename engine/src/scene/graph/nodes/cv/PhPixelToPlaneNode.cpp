#include "scene/graph/nodes/cv/PhPixelToPlaneNode.hpp"

#include "device/sensor/PhSensor.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>
#include <numbers>

namespace {
constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
// A ray this close to level meets the plane too far off to mean anything.
constexpr float kLevel = 1e-4f;
} // namespace

struct PhPixelToPlaneNode::Impl {
  float height = 0.0f;
};

PhPixelToPlaneNode::PhPixelToPlaneNode() : _impl(std::make_unique<Impl>()) {
  setName("Pixel To Plane");
  addInput("frame", "cameraFrame");
  addInput("pixel", "vec2");
  addInput("position", "vec3");
  addInput("rotation", "vec3");
  addOutput("point", "vec3");
  addOutput("distance", "number");
  addOutput("hit", "bool");
  addOutput("error", "string");
}

PhPixelToPlaneNode::~PhPixelToPlaneNode() = default;

float PhPixelToPlaneNode::getHeight() const { return _impl->height; }

void PhPixelToPlaneNode::setHeight(float metres) {
  if (_impl->height == metres)
    return;
  _impl->height = metres;
  notifyPropertyChanged("height");
}

void PhPixelToPlaneNode::process() {
  PhGraphPort *hit = findOutput("hit");
  PhGraphPort *error = findOutput("error");
  const auto miss = [&](const std::string &why) {
    hit->setValue(PhVariant(false));
    error->setValue(PhVariant(why));
  };

  const auto frame = findInput("frame")->value().getAs<PhCameraFrame>();
  if (!frame || !frame->intrinsics.isValid())
    return miss("No camera frame with intrinsics: wire the Camera Sensor's "
                "frame.");
  const auto pixel = findInput("pixel")->value().getAs<PhVector2f>();
  if (!pixel)
    return miss("No pixel.");
  const auto position = findInput("position")->value().getAs<PhVector3f>();
  const auto rotation = findInput("rotation")->value().getAs<PhVector3f>();
  const PhVector3f eye = position ? *position : PhVector3f::Zero();
  const PhQuaternionf turn =
      rotation ? PhQuaternionf::fromEulerYXZ(*rotation * kDegree)
               : PhQuaternionf::Identity();

  // Optical (y down) to the camera node's axes (y up), then turned as it is.
  PhVector3f ray = frame->intrinsics.rayThrough(pixel->x(), pixel->y());
  ray = PhVector3f(ray.x(), -ray.y(), ray.z());
  ray = turn * ray;

  const float rise = _impl->height - eye.y();
  if (std::abs(ray.y()) < kLevel || rise / ray.y() <= 0.0f)
    return miss("The ray does not meet the plane.");
  const float along = rise / ray.y();
  findOutput("point")->setValue(
      PhVariant(std::make_shared<PhVector3f>(PhVector3f(eye + ray * along))));
  findOutput("distance")->setValue(PhVariant(static_cast<double>(along)));
  hit->setValue(PhVariant(true));
  error->setValue(PhVariant(std::string()));
}

PH_REGISTRATION {
  PhType<PhPixelToPlaneNode>("PixelToPlaneNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta(PhMeta::Description,
                 "Where a pixel of a camera's picture lies on a level surface "
                 "of known height: the camera's ray, through its lens, to the "
                 "plane.")
      .property("height", &PhPixelToPlaneNode::getHeight,
                &PhPixelToPlaneNode::setHeight)
      .meta(PhMeta::Description,
            "The plane's height (y), in metres, in the frame the camera's "
            "position is given in: a table's top, plus half a ball's "
            "diameter to aim at its middle.");
}
