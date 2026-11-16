#include "PhPclVoxelDownsampleNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhPclPointCloud.hpp"

#include <algorithm>

struct PhPclVoxelDownsampleNode::Impl {
  float leafSize = 0.02f;
  PhPointCloud *lastInput = nullptr; // identity only; not dereferenced
  std::shared_ptr<PhPointCloud> cloud;
};

PhPclVoxelDownsampleNode::PhPclVoxelDownsampleNode()
    : _impl(std::make_unique<Impl>()) {
  setName("PCL Voxel Downsample");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("pointCloud", "pointCloud");
  addOutput("pointCloud", "pointCloud");
  addOutput("count", "number");
}

PhPclVoxelDownsampleNode::~PhPclVoxelDownsampleNode() = default;

float PhPclVoxelDownsampleNode::leafSize() const { return _impl->leafSize; }

void PhPclVoxelDownsampleNode::setLeafSize(float metres) {
  // Below a millimetre the octree's depth explodes for no visible gain.
  metres = std::max(0.001f, metres);
  if (_impl->leafSize == metres)
    return;
  _impl->leafSize = metres;
  _impl->lastInput = nullptr;
  notifyPropertyChanged("leafSize");
}

void PhPclVoxelDownsampleNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhPointCloud> input =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhPointCloud>();
  if (!input) {
    _impl->cloud.reset();
    _impl->lastInput = nullptr;
  } else if (input.get() != _impl->lastInput) {
    _impl->cloud = std::make_shared<PhPointCloud>(
        PhPcl::voxelDownsample(*input, _impl->leafSize));
    _impl->lastInput = input.get();
  }

  if (!outs.empty())
    outs[0]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(
        static_cast<double>(_impl->cloud ? _impl->cloud->getPointCount() : 0));
}

PH_REGISTRATION {
  PhType<PhPclVoxelDownsampleNode>("PclVoxelDownsampleNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property("leafSize", &PhPclVoxelDownsampleNode::leafSize,
                &PhPclVoxelDownsampleNode::setLeafSize);
}
