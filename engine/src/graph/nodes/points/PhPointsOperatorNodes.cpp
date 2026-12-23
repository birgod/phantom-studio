#include "graph/nodes/points/PhPointsOperatorNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

PhPointsOperatorNode::PhPointsOperatorNode() : _status(this) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("points", "points");
  addOutput("points", "points");
}

PhPointsOperatorNode::~PhPointsOperatorNode() = default;

PhDiagnostic PhPointsOperatorNode::status() const { return _status.get(); }

void PhPointsOperatorNode::process() {
  const auto points = findInput("points")->value().getAs<PhGpuPoints>();
  give(points ? make(*points) : nullptr, points != nullptr);
}

void PhPointsOperatorNode::give(std::shared_ptr<PhGpuPoints> points,
                                bool asked) {
  // ⚠️ Not how many: another status is a change that runs the node again, and a
  // live cloud has another count every time. The pin says it.
  if (points)
    _status.ok("Ready");
  else if (asked)
    _status.error("The GPU could not make the points.");
  else
    _status.info("Waiting for points.");
  findOutput("points")->setValue(points ? PhVariant(std::move(points))
                                        : PhVariant());
}

// A setting, kept as `value` makes it of what is given.
#define PH_POINTS_VALUE(Node, Type, Name, getter, member, value)               \
  void Node::set##Name(Type given) {                                           \
    const auto next = value;                                                   \
    if (member == next)                                                        \
      return;                                                                  \
    member = next;                                                             \
    notifyPropertyChanged(#getter);                                            \
  }                                                                            \
  Type Node::getter() const { return member; }

PhTransformPointsNode::PhTransformPointsNode() { setName("Transform Points"); }

PH_POINTS_VALUE(PhTransformPointsNode, const PhVector3f &, Translation,
                translation, _translation, given)
PH_POINTS_VALUE(PhTransformPointsNode, const PhVector3f &, Rotation, rotation,
                _rotation, given)
PH_POINTS_VALUE(PhTransformPointsNode, const PhVector3f &, Scale, scale, _scale,
                given)
PH_POINTS_VALUE(PhTransformPointsNode, float, PointSize, pointSize, _pointSize,
                std::max(given, 0.0f))

std::shared_ptr<PhGpuPoints>
PhTransformPointsNode::make(const PhGpuPoints &points) {
  constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;
  const Eigen::Affine3f by =
      Eigen::Translation3f(_translation.toEigen()) *
      PhQuaternionf::fromEulerYXZ(PhVector3f(_rotation * kRadian)).toEigen() *
      Eigen::Scaling(_scale.toEigen());
  return PhPointOps::transform(points, PhMatrix4f(by.matrix()), _pointSize);
}

PhNoisePointsNode::PhNoisePointsNode() { setName("Noise Points"); }

PH_POINTS_VALUE(PhNoisePointsNode, PhPointNoiseTarget, Target, target,
                _noise.target, given)
PH_POINTS_VALUE(PhNoisePointsNode, const PhVector3f &, Amount, amount,
                _noise.amount, given)
PH_POINTS_VALUE(PhNoisePointsNode, float, NoiseScale, noiseScale, _noise.scale,
                std::max(given, 0.001f))
PH_POINTS_VALUE(PhNoisePointsNode, int, Octaves, octaves, _noise.octaves,
                std::clamp(given, 1, 8))
PH_POINTS_VALUE(PhNoisePointsNode, float, Speed, speed, _speed, given)
PH_POINTS_VALUE(PhNoisePointsNode, int, Seed, seed, _noise.seed, given)

// Goes on by itself, but costs nothing while it stands still.
bool PhNoisePointsNode::needsGraphTick() const { return _moved; }

std::shared_ptr<PhGpuPoints>
PhNoisePointsNode::make(const PhGpuPoints &points) {
  _moved = false;
  _noise.phase = static_cast<float>(_gone);
  return PhPointOps::noise(points, _noise);
}

void PhNoisePointsNode::onStart() {
  _moved = _moved || _gone != 0.0;
  _gone = 0.0;
}

void PhNoisePointsNode::onUpdate(double deltaTime) {
  const double on = std::max(0.0, deltaTime) * _speed;
  if (on == 0.0 || !std::isfinite(on))
    return;
  _gone += on;
  _moved = true;
}

PhFilterPointsNode::PhFilterPointsNode() { setName("Filter Points"); }

PH_POINTS_VALUE(PhFilterPointsNode, PhPointFilterBy, By, by, _filter.by, given)
PH_POINTS_VALUE(PhFilterPointsNode, const PhVector3f &, Center, center,
                _filter.center, given)
PH_POINTS_VALUE(PhFilterPointsNode, const PhVector3f &, Size, size,
                _filter.size, given)
PH_POINTS_VALUE(PhFilterPointsNode, float, Radius, radius, _filter.radius,
                std::max(given, 0.0f))
PH_POINTS_VALUE(PhFilterPointsNode, const PhColor &, Color, color,
                _filter.color, given)
PH_POINTS_VALUE(PhFilterPointsNode, float, Tolerance, tolerance,
                _filter.tolerance, std::clamp(given, 0.0f, 1.0f))
PH_POINTS_VALUE(PhFilterPointsNode, const PhVector2f &, Range, range,
                _filter.range, given)
PH_POINTS_VALUE(PhFilterPointsNode, float, Share, share, _filter.share,
                std::clamp(given, 0.0f, 1.0f))
PH_POINTS_VALUE(PhFilterPointsNode, int, Seed, seed, _filter.seed, given)
PH_POINTS_VALUE(PhFilterPointsNode, bool, Invert, invert, _filter.invert, given)

std::shared_ptr<PhGpuPoints>
PhFilterPointsNode::make(const PhGpuPoints &points) {
  return PhPointOps::filter(points, _filter);
}

PhColorPointsNode::PhColorPointsNode() { setName("Color Points"); }

PH_POINTS_VALUE(PhColorPointsNode, PhPointColorBy, By, by, _coloring.by, given)
PH_POINTS_VALUE(PhColorPointsNode, const PhColor &, Color, color,
                _coloring.color, given)
PH_POINTS_VALUE(PhColorPointsNode, const PhColor &, ColorTo, colorTo,
                _coloring.colorTo, given)
PH_POINTS_VALUE(PhColorPointsNode, const PhVector2f &, Range, range,
                _coloring.range, given)
PH_POINTS_VALUE(PhColorPointsNode, const PhVector3f &, Center, center,
                _coloring.center, given)
PH_POINTS_VALUE(PhColorPointsNode, bool, Multiply, multiply, _coloring.multiply,
                given)
PH_POINTS_VALUE(PhColorPointsNode, float, Amount, amount, _coloring.amount,
                std::clamp(given, 0.0f, 1.0f))

std::shared_ptr<PhGpuPoints>
PhColorPointsNode::make(const PhGpuPoints &points) {
  return PhPointOps::color(points, _coloring);
}

#undef PH_POINTS_VALUE

struct PhMergePointsNode::Impl {
  int pins = 2;
  // Pins there are no longer, to come back with their wires.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
};

PhMergePointsNode::PhMergePointsNode() : _impl(std::make_unique<Impl>()) {
  setName("Merge Points");
  removePortByName("points");
  addOutput("points", "points");
  syncPins();
}

PhMergePointsNode::~PhMergePointsNode() = default;

int PhMergePointsNode::pinCount() const { return _impl->pins; }
void PhMergePointsNode::setPinCount(int count) {
  count = std::clamp(count, 1, MostPins);
  if (_impl->pins == count)
    return;
  _impl->pins = count;
  syncPins();
  notifyPropertyChanged("pinCount");
}

void PhMergePointsNode::syncPins() {
  for (int i = 1; i <= MostPins; ++i) {
    const std::string name = std::format("in{}", i);
    PhGraphPort *port = findInput(name);
    if (i > _impl->pins) {
      if (port)
        _impl->formerPins[name] = detachPort(port);
    } else if (!port) {
      if (auto former = _impl->formerPins.extract(name))
        addPort(std::move(former.mapped()));
      else
        addInput(name, "points");
    }
  }
}

void PhMergePointsNode::process() {
  std::vector<std::shared_ptr<PhGpuPoints>> all;
  for (const PhGraphPort *port : inputs())
    if (auto points = port->value().getAs<PhGpuPoints>())
      all.push_back(std::move(points));
  // One alone is what comes out.
  give(all.size() == 1 ? all.front() : PhPointOps::merge(all), !all.empty());
}

std::shared_ptr<PhGpuPoints>
PhMergePointsNode::make(const PhGpuPoints & /*points*/) {
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhPointsOperatorNode>("PointsOperatorNode")
      .module("Graph")
      .base<PhGraphNode>()
      .readOnlyProperty("status", &PhPointsOperatorNode::status);

  PhType<PhTransformPointsNode>("TransformPointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhPointsOperatorNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Transform Points")
      .typeMeta(PhMeta::Description,
                "Moves, turns and scales points about the origin, on the GPU.")
      .property("translation", &PhTransformPointsNode::translation,
                &PhTransformPointsNode::setTranslation)
      .meta(PhMeta::Unit, "m")
      .property("rotation", &PhTransformPointsNode::rotation,
                &PhTransformPointsNode::setRotation)
      .meta(PhMeta::Unit, "deg")
      .property("scale", &PhTransformPointsNode::scale,
                &PhTransformPointsNode::setScale)
      .meta(PhMeta::Description,
            "How far apart they are, not how large each is.")
      .property("pointSize", &PhTransformPointsNode::pointSize,
                &PhTransformPointsNode::setPointSize)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Times how large each is: a point's square, or the copy of a mesh "
            "that stands on it.");

  PhType<PhNoisePointsNode>("NoisePointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhPointsOperatorNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Noise Points")
      .typeMeta(PhMeta::Description,
                "Moves points by noise, on the GPU: near ones nearly alike, "
                "and the same way every time the scene plays.")
      .property("target", &PhNoisePointsNode::target,
                &PhNoisePointsNode::setTarget)
      .meta(PhMeta::Description,
            "Position moves them to and fro, Swirl round one another without "
            "bunching up, Size makes them larger and smaller.")
      .property("amount", &PhNoisePointsNode::amount,
                &PhNoisePointsNode::setAmount)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far at most along each axis, in metres. For Size the first "
            "is how much of it: at 1 a point goes from nothing to twice.")
      .property("noiseScale", &PhNoisePointsNode::noiseScale,
                &PhNoisePointsNode::setNoiseScale)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far apart two points are that move as if they had nothing to "
            "do with one another.")
      .readOnlyProperty("hasOctaves",
                        [](const PhNoisePointsNode &node) {
                          return node.target() != PhPointNoiseTarget::Swirl;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("octaves", &PhNoisePointsNode::octaves,
                &PhNoisePointsNode::setOctaves)
      .meta(PhMeta::EditorVisibleWhen, "hasOctaves")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::Description,
            "How much finer movement there is on top: each is half as far and "
            "between points half as far apart.")
      .property("speed", &PhNoisePointsNode::speed,
                &PhNoisePointsNode::setSpeed)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How fast it changes while the scene plays. 0 stands still.")
      .property("seed", &PhNoisePointsNode::seed, &PhNoisePointsNode::setSeed)
      .meta(PhMeta::Description, "Another one moves them another way.");

  PhType<PhFilterPointsNode>("FilterPointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhPointsOperatorNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Filter Points")
      .typeMeta(PhMeta::Description,
                "Shows only some of the points, on the GPU. The others stay "
                "among them without being shown.")
      .property("by", &PhFilterPointsNode::by, &PhFilterPointsNode::setBy)
      .meta(PhMeta::Description,
            "Those in a box or a sphere, near a colour, of an intensity (a "
            "depth camera's distance), or a share of all of them at random.")
      .readOnlyProperty("hasCenter",
                        [](const PhFilterPointsNode &node) {
                          return node.by() == PhPointFilterBy::Box ||
                                 node.by() == PhPointFilterBy::Sphere;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("center", &PhFilterPointsNode::center,
                &PhFilterPointsNode::setCenter)
      .meta(PhMeta::EditorVisibleWhen, "hasCenter")
      .property("size", &PhFilterPointsNode::size, &PhFilterPointsNode::setSize)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Box)
      .property("radius", &PhFilterPointsNode::radius,
                &PhFilterPointsNode::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Sphere)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .property("color", &PhFilterPointsNode::color,
                &PhFilterPointsNode::setColor)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Color)
      .property("tolerance", &PhFilterPointsNode::tolerance,
                &PhFilterPointsNode::setTolerance)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Color)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far from the colour: 0 is that very one, 1 every colour.")
      .property("range", &PhFilterPointsNode::range,
                &PhFilterPointsNode::setRange)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Intensity)
      .property("share", &PhFilterPointsNode::share,
                &PhFilterPointsNode::setShare)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Share)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("seed", &PhFilterPointsNode::seed, &PhFilterPointsNode::setSeed)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointFilterBy::Share)
      .meta(PhMeta::Description, "Another one picks others.")
      .property("invert", &PhFilterPointsNode::invert,
                &PhFilterPointsNode::setInvert)
      .meta(PhMeta::Description, "Shows the others instead.");

  PhType<PhColorPointsNode>("ColorPointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhPointsOperatorNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Color Points")
      .typeMeta(PhMeta::Description,
                "Colours points on the GPU, all alike or by where they are, "
                "how fast they go or how intense they are.")
      .property("by", &PhColorPointsNode::by, &PhColorPointsNode::setBy)
      .readOnlyProperty("hasRange",
                        [](const PhColorPointsNode &node) {
                          return node.by() != PhPointColorBy::Constant;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("color", &PhColorPointsNode::color,
                &PhColorPointsNode::setColor)
      .property("colorTo", &PhColorPointsNode::colorTo,
                &PhColorPointsNode::setColorTo)
      .meta(PhMeta::EditorVisibleWhen, "hasRange")
      .property("range", &PhColorPointsNode::range,
                &PhColorPointsNode::setRange)
      .meta(PhMeta::EditorVisibleWhen, "hasRange")
      .meta(PhMeta::Description,
            "What has the first colour and what the other; in between they "
            "mix.")
      .property("center", &PhColorPointsNode::center,
                &PhColorPointsNode::setCenter)
      .meta(PhMeta::EditorVisibleWhen, "by")
      .meta(PhMeta::EditorVisibleEquals, PhPointColorBy::Distance)
      .property("multiply", &PhColorPointsNode::multiply,
                &PhColorPointsNode::setMultiply)
      .meta(PhMeta::Description,
            "Tints the colour they have instead of taking its place.")
      .property("amount", &PhColorPointsNode::amount,
                &PhColorPointsNode::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhMergePointsNode>("MergePointsNode")
      .module("Graph")
      .constructor<>()
      .base<PhPointsOperatorNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Merge Points")
      .typeMeta(PhMeta::Description,
                "All the points of several inputs together, on the GPU.")
      .property("pinCount", &PhMergePointsNode::pinCount,
                &PhMergePointsNode::setPinCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhMergePointsNode::MostPins)
      .meta(PhMeta::Description, "How many inputs there are.");
}
