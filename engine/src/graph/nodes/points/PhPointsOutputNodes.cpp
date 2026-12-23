#include "graph/nodes/points/PhPointsOutputNodes.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPointOps.hpp"
#include "resource/3d/PhPointCloudResource.hpp"

#include <utility>

struct PhPointsToResourceNode::Impl {
  explicit Impl(PhPointsToResourceNode *node) : status(node) {}

  PhRef<PhPointCloudResource> pointCloud;
  std::shared_ptr<PhGpuPoints> pushed;
  PhStatus status;
};

PhPointsToResourceNode::PhPointsToResourceNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Points To Resource");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("points", "points");
}

PhPointsToResourceNode::~PhPointsToResourceNode() = default;

PhRef<PhPointCloudResource> PhPointsToResourceNode::pointCloud() const {
  return _impl->pointCloud;
}

void PhPointsToResourceNode::setPointCloud(
    PhRef<PhPointCloudResource> pointCloud) {
  _impl->pointCloud = std::move(pointCloud);
  _impl->pushed.reset();
  notifyPropertyChanged("pointCloud");
}

PhDiagnostic PhPointsToResourceNode::status() const {
  return _impl->status.get();
}

void PhPointsToResourceNode::process() {
  Impl &d = *_impl;
  auto *target = d.pointCloud.get();
  if (!target) {
    d.status.info("Choose the point cloud to put them in.");
    return;
  }
  auto points = findInput("points")->value().getAs<PhGpuPoints>();
  if (!points) {
    d.status.info("Waiting for points.");
    return;
  }
  if (points == d.pushed)
    return;
  d.status.ok("Ready");
  target->setGpuPoints(points);
  d.pushed = std::move(points);
}

struct PhAnalyzePointsNode::Impl {
  PhPointSurvey survey;
  // To be asked about, once the last answer is there.
  std::shared_ptr<PhGpuPoints> next;
  std::shared_ptr<PhGpuPoints> seen;
  // The answer on its way is of points there are no longer.
  bool stale = false;
};

PhAnalyzePointsNode::PhAnalyzePointsNode() : _impl(std::make_unique<Impl>()) {
  setName("Analyze Points");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("points", "points");
  addOutput("count", "number");
  addOutput("center", "vec3");
  addOutput("min", "vec3");
  addOutput("max", "vec3");
}

PhAnalyzePointsNode::~PhAnalyzePointsNode() = default;

bool PhAnalyzePointsNode::needsGraphTick() const {
  return _impl->next || _impl->survey.isPending();
}

void PhAnalyzePointsNode::process() {
  Impl &d = *_impl;
  const auto give = [&](const PhPointSurvey::Result &result) {
    findOutput("count")->setValue(static_cast<double>(result.count));
    const auto place = [&](const char *output, const PhVector3f &at) {
      findOutput(output)->setValue(
          result.count > 0 ? PhVariant(std::make_shared<PhVector3f>(at))
                           : PhVariant());
    };
    place("center", result.center);
    place("min", result.min);
    place("max", result.max);
  };
  auto points = findInput("points")->value().getAs<PhGpuPoints>();
  if (points != d.seen) {
    d.seen = points;
    d.next = std::move(points);
    d.stale = !d.next && d.survey.isPending();
    if (!d.next)
      give({});
  }
  if (const auto result = d.survey.take();
      result && !std::exchange(d.stale, false))
    give(*result);
  // Whether it could be asked or not: a GPU that would not is not asked every
  // frame about the same ones.
  if (d.next && !d.survey.isPending()) {
    d.stale = false;
    d.survey.ask(*d.next);
    d.next.reset();
  }
}

PH_REGISTRATION {
  PhType<PhPointsToResourceNode>("PointsToResourceNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Points To Resource")
      .typeMeta(PhMeta::Description,
                "Puts points in a point cloud asset without leaving the GPU, "
                "to be drawn, to send out particles or to stand copies of a "
                "mesh on.")
      .property("pointCloud", &PhPointsToResourceNode::pointCloud,
                &PhPointsToResourceNode::setPointCloud)
      .meta(PhMeta::NoLease)
      .readOnlyProperty("status", &PhPointsToResourceNode::status);

  PhType<PhAnalyzePointsNode>("AnalyzePointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Analyze Points")
      .typeMeta(PhMeta::Description,
                "How many points are shown, their middle and the box they take "
                "up, some frames late as the GPU is not waited for.");
}
