#include "PhPclMinCutNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

namespace {

struct Answer {
  std::shared_ptr<PhPointCloud> cloud;
  std::shared_ptr<PhPointCloud> object;
  std::shared_ptr<PhPointCloud> rest;
  size_t count = 0;
  double flow = 0.0;
};

std::shared_ptr<PhPointCloud> part(const PhPointCloud &cloud,
                                   const std::vector<int> &indices) {
  // The part alone, in its own colours.
  std::vector<PhPointCloud::Point> points;
  points.reserve(indices.size());
  for (const int i : indices) {
    PhPointCloud::Point point;
    if (!cloud.readPosition(static_cast<uint32_t>(i), point.position))
      continue;
    if (!cloud.readColor(static_cast<uint32_t>(i), point.color))
      point.color = PhColor::White;
    cloud.readIntensity(static_cast<uint32_t>(i), point.intensity);
    points.push_back(point);
  }
  auto out = std::make_shared<PhPointCloud>();
  out->setPoints(points);
  out->setFrameId(cloud.getFrameId());
  out->setTimestampNs(cloud.getTimestampNs());
  out->setSensorToLocal(cloud.getSensorToLocal());
  return out;
}

} // namespace

struct PhPclMinCutNode::Impl {
  std::shared_ptr<const PhPointCloud> input;
  PhPcl::MinCutSettings settings;
  Answer result;
  Answer shown;
};

PhPclMinCutNode::PhPclMinCutNode() : _impl(std::make_unique<Impl>()) {
  setName("Min-Cut");
  addOutput("pointCloud", "pointCloud");
  addOutput("object", "pointCloud");
  addOutput("rest", "pointCloud");
  addOutput("count", "number");
  addOutput("flow", "number");
  addOutput("milliseconds", "number");
}

PhPclMinCutNode::~PhPclMinCutNode() = default;

bool PhPclMinCutNode::snapshot(
    const std::shared_ptr<const PhPointCloud> &cloud) {
  _impl->input = cloud;
  _impl->settings = settings;
  return true;
}

void PhPclMinCutNode::compute() {
  const PhPcl::MinCut cut = PhPcl::minCut(*_impl->input, _impl->settings);
  Answer answer;
  answer.cloud = std::make_shared<PhPointCloud>(
      PhPcl::colouredByCluster(*_impl->input, {cut.object}, true));
  answer.object = part(*_impl->input, cut.object);
  answer.rest = part(*_impl->input, cut.rest);
  answer.count = cut.object.size();
  answer.flow = cut.flow;
  _impl->result = std::move(answer);
  _impl->input.reset();
}

void PhPclMinCutNode::adopt() { _impl->shown = std::move(_impl->result); }

void PhPclMinCutNode::publish() {
  const Answer &a = _impl->shown;
  findOutput("pointCloud")
      ->setValue(a.cloud ? PhVariant(a.cloud) : PhVariant());
  findOutput("object")->setValue(a.object ? PhVariant(a.object) : PhVariant());
  findOutput("rest")->setValue(a.rest ? PhVariant(a.rest) : PhVariant());
  findOutput("count")->setValue(static_cast<double>(a.count));
  findOutput("flow")->setValue(a.flow);
  findOutput("milliseconds")->setValue(lastMilliseconds());
}

void PhPclMinCutNode::clear() { _impl->shown = {}; }

PH_REGISTRATION {
  using N = PhPclMinCutNode;
  PhType<N>("PclMinCutNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhPclAsyncNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Min-Cut"))
      .property(
          "seed", [](const N &n) { return n.settings.seed; },
          [](N &n, const PhVector3f &v) {
            n.settings.seed = v;
            n.noteSetting("seed");
          })
      .meta(PhMeta::Description,
            "A point on the object, in the cloud's frame. The nearest point of "
            "the cloud is taken.")
      .property(
          "radius", [](const N &n) { return n.settings.radius; },
          [](N &n, float v) {
            n.settings.radius = std::max(1e-4f, v);
            n.noteSetting("radius");
          })
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres from the seed beyond which a point is pushed towards the "
            "rest: about how big the object is.")
      .property(
          "sigma", [](const N &n) { return n.settings.sigma; },
          [](N &n, float v) {
            n.settings.sigma = std::max(1e-4f, v);
            n.noteSetting("sigma");
          })
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres apart at which two neighbours hold together half as "
            "hard. About the spacing of the points.")
      .property(
          "neighbours", [](const N &n) { return n.settings.neighbours; },
          [](N &n, int v) {
            n.settings.neighbours = std::max(1, v);
            n.noteSetting("neighbours");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "Neighbours each point is joined to.")
      .property(
          "sourceWeight", [](const N &n) { return n.settings.sourceWeight; },
          [](N &n, float v) {
            n.settings.sourceWeight = std::max(0.0f, v);
            n.noteSetting("sourceWeight");
          })
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "How hard every point is pulled towards the object.");
}
