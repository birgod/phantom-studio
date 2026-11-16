#include "PhPclSupervoxelNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

namespace {

struct Answer {
  std::shared_ptr<PhPointCloud> cloud;
  std::shared_ptr<PhPointCloud> centroids;
  std::shared_ptr<PhTensor> adjacency;
  std::shared_ptr<PhTensor> table;
  size_t count = 0;
};

} // namespace

struct PhPclSupervoxelNode::Impl {
  std::shared_ptr<const PhPointCloud> input;
  PhPcl::SupervoxelSettings settings;
  Answer result;
  Answer shown;
};

PhPclSupervoxelNode::PhPclSupervoxelNode() : _impl(std::make_unique<Impl>()) {
  setName("Supervoxels");
  addOutput("pointCloud", "pointCloud");
  addOutput("centroids", "pointCloud");
  addOutput("adjacency", "tensor");
  addOutput("clusters", "tensor");
  addOutput("count", "number");
  addOutput("milliseconds", "number");
}

PhPclSupervoxelNode::~PhPclSupervoxelNode() = default;

bool PhPclSupervoxelNode::snapshot(
    const std::shared_ptr<const PhPointCloud> &cloud) {
  _impl->input = cloud;
  _impl->settings = settings;
  return true;
}

void PhPclSupervoxelNode::compute() {
  const PhPcl::Supervoxels found =
      PhPcl::supervoxels(*_impl->input, _impl->settings);
  Answer answer;
  answer.cloud = std::make_shared<PhPointCloud>(
      PhPcl::colouredByCluster(*_impl->input, found.clusters, false));
  answer.centroids = std::make_shared<PhPointCloud>(found.centroids);
  if (!found.adjacency.empty()) {
    std::vector<float> pairs;
    pairs.reserve(found.adjacency.size() * 2);
    for (const auto &[a, b] : found.adjacency) {
      pairs.push_back(static_cast<float>(a));
      pairs.push_back(static_cast<float>(b));
    }
    answer.adjacency = PhTensor::fromFloats(
        {static_cast<int64_t>(found.adjacency.size()), 2}, pairs.data());
  }
  answer.table = PhPcl::clusterTable(*_impl->input, found.clusters);
  answer.count = found.clusters.size();
  _impl->result = std::move(answer);
  _impl->input.reset();
}

void PhPclSupervoxelNode::adopt() { _impl->shown = std::move(_impl->result); }

void PhPclSupervoxelNode::publish() {
  const Answer &a = _impl->shown;
  findOutput("pointCloud")
      ->setValue(a.cloud ? PhVariant(a.cloud) : PhVariant());
  findOutput("centroids")
      ->setValue(a.centroids ? PhVariant(a.centroids) : PhVariant());
  findOutput("adjacency")
      ->setValue(a.adjacency ? PhVariant(a.adjacency) : PhVariant());
  findOutput("clusters")->setValue(a.table ? PhVariant(a.table) : PhVariant());
  findOutput("count")->setValue(static_cast<double>(a.count));
  findOutput("milliseconds")->setValue(lastMilliseconds());
}

void PhPclSupervoxelNode::clear() { _impl->shown = {}; }

#define PH_SUPERVOXEL_FLOAT(name, member, low, step, text)                     \
  property(                                                                    \
      name, [](const N &n) { return n.settings.member; },                      \
      [](N &n, float v) {                                                      \
        n.settings.member = std::max(low, v);                                  \
        n.noteSetting(name);                                                   \
      })                                                                       \
      .meta(PhMeta::Min, low)                                                  \
      .meta(PhMeta::Step, step)                                                \
      .meta(PhMeta::Description, text)

PH_REGISTRATION {
  using N = PhPclSupervoxelNode;
  PhType<N>("PclSupervoxelNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhPclAsyncNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Supervoxels"))
      .PH_SUPERVOXEL_FLOAT("voxelResolution", voxelResolution, 0.001f, 0.001f,
                           "Metres across a voxel: the finest a patch's edge "
                           "can follow.")
      .PH_SUPERVOXEL_FLOAT("seedResolution", seedResolution, 0.002f, 0.01f,
                           "Metres between the seeds patches grow from: about "
                           "how big a patch is.")
      .PH_SUPERVOXEL_FLOAT(
          "colourImportance", colourImportance, 0.0f, 0.1f,
          "How much a difference in colour keeps voxels apart.")
      .PH_SUPERVOXEL_FLOAT("spatialImportance", spatialImportance, 0.0f, 0.1f,
                           "How much distance keeps voxels apart. More makes "
                           "rounder, more even patches.")
      .PH_SUPERVOXEL_FLOAT("normalImportance", normalImportance, 0.0f, 0.1f,
                           "How much a difference in normal keeps voxels "
                           "apart.")
      .property(
          "cameraTransform",
          [](const N &n) { return n.settings.cameraTransform; },
          [](N &n, bool v) {
            n.settings.cameraTransform = v;
            n.noteSetting("cameraTransform");
          })
      .meta(PhMeta::Description,
            "The cloud is one camera's, looking down +z: voxels are made "
            "bigger with distance as its pixels are. Off for a cloud put "
            "together from several, or not seen from the origin.");
}
#undef PH_SUPERVOXEL_FLOAT
