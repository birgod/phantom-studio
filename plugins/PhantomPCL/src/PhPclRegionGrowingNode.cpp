#include "PhPclRegionGrowingNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

struct PhPclRegionGrowingNode::Impl {
  std::shared_ptr<const PhPointCloud> input;
  PhPcl::RegionGrowingSettings settings;
  bool keepRest = true;

  std::shared_ptr<PhPointCloud> result;
  std::shared_ptr<PhTensor> resultTable;
  size_t resultCount = 0;

  std::shared_ptr<PhPointCloud> shown;
  std::shared_ptr<PhTensor> table;
  size_t count = 0;
};

PhPclRegionGrowingNode::PhPclRegionGrowingNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Region Growing");
  addOutput("pointCloud", "pointCloud");
  addOutput("clusters", "tensor");
  addOutput("count", "number");
  addOutput("milliseconds", "number");
}

PhPclRegionGrowingNode::~PhPclRegionGrowingNode() = default;

bool PhPclRegionGrowingNode::snapshot(
    const std::shared_ptr<const PhPointCloud> &cloud) {
  _impl->input = cloud;
  _impl->settings = settings;
  _impl->keepRest = keepRest;
  return true;
}

void PhPclRegionGrowingNode::compute() {
  const PhPcl::Clusters clusters =
      PhPcl::regionGrowing(*_impl->input, _impl->settings);
  _impl->result = std::make_shared<PhPointCloud>(
      PhPcl::colouredByCluster(*_impl->input, clusters, _impl->keepRest));
  _impl->resultTable = PhPcl::clusterTable(*_impl->input, clusters);
  _impl->resultCount = clusters.size();
  _impl->input.reset();
}

void PhPclRegionGrowingNode::adopt() {
  _impl->shown = std::move(_impl->result);
  _impl->table = std::move(_impl->resultTable);
  _impl->count = _impl->resultCount;
}

void PhPclRegionGrowingNode::publish() {
  findOutput("pointCloud")
      ->setValue(_impl->shown ? PhVariant(_impl->shown) : PhVariant());
  findOutput("clusters")
      ->setValue(_impl->table ? PhVariant(_impl->table) : PhVariant());
  findOutput("count")->setValue(static_cast<double>(_impl->count));
  findOutput("milliseconds")->setValue(lastMilliseconds());
}

void PhPclRegionGrowingNode::clear() {
  _impl->shown.reset();
  _impl->table.reset();
  _impl->count = 0;
}

PH_REGISTRATION {
  using N = PhPclRegionGrowingNode;
  PhType<N>("PclRegionGrowingNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhPclAsyncNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Region Growing"))
      .property(
          "smoothness", [](const N &n) { return n.settings.smoothness; },
          [](N &n, float v) {
            n.settings.smoothness = std::max(0.0f, v);
            n.noteSetting("smoothness");
          })
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Degrees two neighbours' normals may differ by and still be one "
            "surface.")
      .property(
          "curvature", [](const N &n) { return n.settings.curvature; },
          [](N &n, float v) {
            n.settings.curvature = std::max(0.0f, v);
            n.noteSetting("curvature");
          })
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "How curved a point may be and still grow the surface further. "
            "Smaller stops at edges and corners.")
      .property(
          "neighbours", [](const N &n) { return n.settings.neighbours; },
          [](N &n, int v) {
            n.settings.neighbours = std::max(1, v);
            n.noteSetting("neighbours");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "Neighbours each point is compared with.")
      .property(
          "normalNeighbours",
          [](const N &n) { return n.settings.normalNeighbours; },
          [](N &n, int v) {
            n.settings.normalNeighbours = std::max(3, v);
            n.noteSetting("normalNeighbours");
          })
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Description,
            "Neighbours a point's normal is worked out from. More is smoother.")
      .property(
          "smallest", [](const N &n) { return n.settings.smallest; },
          [](N &n, int v) {
            n.settings.smallest = std::max(1, v);
            n.noteSetting("smallest");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "Points a part needs to count.")
      .property(
          "largest", [](const N &n) { return n.settings.largest; },
          [](N &n, int v) {
            n.settings.largest = std::max(1, v);
            n.noteSetting("largest");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "Points beyond which a part is left out.")
      .property(
          "keepRest", [](const N &n) { return n.keepRest; },
          [](N &n, bool v) {
            n.keepRest = v;
            n.noteSetting("keepRest");
          })
      .meta(PhMeta::Description,
            "Keep the points in no part, in grey. Off leaves them out.");
}
