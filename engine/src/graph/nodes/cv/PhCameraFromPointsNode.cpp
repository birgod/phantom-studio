#include "graph/nodes/cv/PhCameraFromPointsNode.hpp"

#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhImage.hpp"
#include "core/PhTensor.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhCameraFromPointsNode::Impl {
  int imageWidth = 1920;
  int imageHeight = 1080;
  bool allowStrays = false;
  float tolerance = 3.0f;
};

PhCameraFromPointsNode::PhCameraFromPointsNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Camera From Points");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("objectPoints", "tensor");
  addInput("imagePoints", "tensor");
  addInput("image", "image");
  addOutput("intrinsics", "tensor");
  addOutput("pose", "tensor");
  addOutput("centre", "vec3");
  addOutput("rms", "number");
  addOutput("error", "string");
}

PhCameraFromPointsNode::~PhCameraFromPointsNode() = default;

#define PH_POINTS_FIELD(Type, Getter, Setter, member, name, limit)             \
  Type PhCameraFromPointsNode::Getter() const { return _impl->member; }        \
  void PhCameraFromPointsNode::Setter(Type value) {                            \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }

PH_POINTS_FIELD(int, imageWidth, setImageWidth, imageWidth, "imageWidth",
                std::max(value, 1))
PH_POINTS_FIELD(int, imageHeight, setImageHeight, imageHeight, "imageHeight",
                std::max(value, 1))
PH_POINTS_FIELD(bool, allowStrays, setAllowStrays, allowStrays, "allowStrays",
                value)
PH_POINTS_FIELD(float, tolerance, setTolerance, tolerance, "tolerance",
                std::max(value, 0.1f))

#undef PH_POINTS_FIELD

void PhCameraFromPointsNode::process() {
  const auto tensorOf = [&](const char *name) {
    auto *port = findInput(name);
    return port ? port->value().getAs<PhTensor>() : nullptr;
  };
  const auto objects = tensorOf("objectPoints");
  const auto pixels = tensorOf("imagePoints");
  auto *imagePort = findInput("image");
  const auto picture =
      imagePort ? imagePort->value().getAs<PhImage>() : nullptr;
  const auto fail = [&](const std::string &error) {
    findOutput("intrinsics")->setValue(PhVariant());
    findOutput("pose")->setValue(PhVariant());
    findOutput("centre")->setValue(PhVariant());
    findOutput("rms")->setValue(0.0);
    findOutput("error")->setValue(error);
  };
  if (!objects || !pixels) {
    fail("");
    return;
  }
  if (!objects->floatData() || objects->rank() != 2 || objects->dim(1) != 3 ||
      !pixels->floatData() || pixels->rank() != 2 || pixels->dim(1) != 2 ||
      objects->dim(0) != pixels->dim(0)) {
    fail("objectPoints has to be rows of x, y, z and imagePoints as many rows "
         "of x, y");
    return;
  }
  std::vector<PhVector3f> places;
  std::vector<PhVector2f> seen;
  for (int64_t i = 0; i < objects->dim(0); ++i) {
    const float *o = objects->floatData() + 3 * i;
    const float *p = pixels->floatData() + 2 * i;
    places.emplace_back(o[0], o[1], o[2]);
    seen.emplace_back(p[0], p[1]);
  }
  const int width = picture ? picture->width() : _impl->imageWidth;
  const int height = picture ? picture->height() : _impl->imageHeight;
  const PhProjectionSolution solved =
      _impl->allowStrays ? phSolveProjectionAllowingStrays(
                               places, seen, width, height, _impl->tolerance)
                         : phSolveProjection(places, seen, width, height);
  if (!solved.solved) {
    fail(solved.error);
    return;
  }
  const PhCameraIntrinsics &k = solved.intrinsics;
  const float K[9] = {k.fx, 0.0f, k.cx, 0.0f, k.fy, k.cy, 0.0f, 0.0f, 1.0f};
  float pose[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      pose[4 * r + c] = solved.opticalFromObject(r, c);
  const Eigen::Matrix4f m = solved.opticalFromObject.toEigen();
  const Eigen::Vector3f centre =
      -(m.topLeftCorner<3, 3>().transpose() * m.topRightCorner<3, 1>());
  findOutput("intrinsics")
      ->setValue(PhVariant(PhTensor::fromFloats({3, 3}, K)));
  findOutput("pose")->setValue(PhVariant(PhTensor::fromFloats({4, 4}, pose)));
  findOutput("centre")->setValue(PhVariant(std::make_shared<PhVector3f>(
      PhVector3f(centre.x(), centre.y(), centre.z()))));
  findOutput("rms")->setValue(solved.rms);
  findOutput("error")->setValue(std::string());
}

PH_REGISTRATION {
  PhType<PhCameraFromPointsNode>("CameraFromPointsNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Camera From Points"))
      .property("imageWidth", &PhCameraFromPointsNode::imageWidth,
                &PhCameraFromPointsNode::setImageWidth)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "The picture's size, when no image is wired to say it.")
      .property("imageHeight", &PhCameraFromPointsNode::imageHeight,
                &PhCameraFromPointsNode::setImageHeight)
      .meta(PhMeta::Min, 1)
      .property("allowStrays", &PhCameraFromPointsNode::allowStrays,
                &PhCameraFromPointsNode::setAllowStrays)
      .meta(PhMeta::Description,
            "Some places are wrong: solve from those most agree on.")
      .property("tolerance", &PhCameraFromPointsNode::tolerance,
                &PhCameraFromPointsNode::setTolerance)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::EditorVisibleWhen, "allowStrays")
      .meta(PhMeta::Description,
            "Pixels a place may land from where it was seen and still agree.");
}
