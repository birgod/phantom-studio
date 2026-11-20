#include "scene/graph/nodes/cv/PhVoxelizeNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhVoxelizeNode::Impl {
  float voxelSize = 0.05f;
  int minPoints = 1;
  PhVoxelPoint point = PhVoxelPoint::Centroid;
  // The cloud the output was made from, held so its address cannot come back
  // as a different cloud.
  std::shared_ptr<PhPointCloud> lastInput;
  std::shared_ptr<PhPointCloud> cloud;
};

PhVoxelizeNode::PhVoxelizeNode() : _impl(std::make_unique<Impl>()) {
  setName("Voxelize");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("pointCloud", "pointCloud");
  addOutput("pointCloud", "pointCloud");
  addOutput("count", "number");
}

PhVoxelizeNode::~PhVoxelizeNode() = default;

float PhVoxelizeNode::voxelSize() const { return _impl->voxelSize; }

void PhVoxelizeNode::setVoxelSize(float metres) {
  metres = std::max(0.001f, metres);
  if (_impl->voxelSize == metres)
    return;
  _impl->voxelSize = metres;
  _impl->lastInput.reset();
  notifyPropertyChanged("voxelSize");
}

int PhVoxelizeNode::minPoints() const { return _impl->minPoints; }

void PhVoxelizeNode::setMinPoints(int points) {
  points = std::max(1, points);
  if (_impl->minPoints == points)
    return;
  _impl->minPoints = points;
  _impl->lastInput.reset();
  notifyPropertyChanged("minPoints");
}

PhVoxelPoint PhVoxelizeNode::point() const { return _impl->point; }

void PhVoxelizeNode::setPoint(PhVoxelPoint point) {
  if (_impl->point == point)
    return;
  _impl->point = point;
  _impl->lastInput.reset();
  notifyPropertyChanged("point");
}

void PhVoxelizeNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhPointCloud> input =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhPointCloud>();
  if (!input) {
    _impl->cloud.reset();
    _impl->lastInput.reset();
  } else if (input != _impl->lastInput) {
    _impl->cloud = std::make_shared<PhPointCloud>(
        phVoxelDownsample(*input, _impl->voxelSize, _impl->point,
                          static_cast<uint32_t>(_impl->minPoints)));
    _impl->lastInput = input;
  }
  if (!outs.empty())
    outs[0]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(
        static_cast<double>(_impl->cloud ? _impl->cloud->getPointCount() : 0));
}

PH_REGISTRATION {
  PhEnum<PhVoxelPoint>("VoxelPoint")
      .module("SceneGraph")
      .value("Centroid", PhVoxelPoint::Centroid)
      .value("Centre", PhVoxelPoint::Centre);

  PhType<PhVoxelizeNode>("VoxelizeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta(PhMeta::Description,
                 "A point cloud thinned to one point per voxel: the mean of "
                 "the points in it, coloured by their mean.")
      .property("voxelSize", &PhVoxelizeNode::voxelSize,
                &PhVoxelizeNode::setVoxelSize)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description, "The side of a voxel, in metres.")
      .property("minPoints", &PhVoxelizeNode::minPoints,
                &PhVoxelizeNode::setMinPoints)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Voxels with fewer points than this are left out: stray readings "
            "go, surfaces stay.")
      .property("point", &PhVoxelizeNode::point, &PhVoxelizeNode::setPoint)
      .meta(PhMeta::Description,
            "Which point stands for a voxel: the mean of its points, or its "
            "centre (a regular grid, for drawing voxels as cubes).");
}
