#include "PhPclParticleTrackerNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

namespace {

struct Answer {
  bool tracking = false;
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f rotation = PhVector3f(0.0f, 0.0f, 0.0f);
  std::shared_ptr<PhPointCloud> placed;
  std::shared_ptr<PhPointCloud> particles;
};

} // namespace

struct PhPclParticleTrackerNode::Impl {
  // Graph thread.
  const PhPointCloud *lastReference = nullptr; // identity only
  uint64_t lastReset = 0;
  bool resetSeen = false;
  uint64_t lastRevision = ~uint64_t(0);
  bool restart = false;

  // Snapshot.
  std::shared_ptr<const PhPointCloud> input;
  std::shared_ptr<const PhPointCloud> reference;
  PhPcl::ParticleTrackerSettings settings;
  bool startOver = false;

  // The worker's alone.
  PhPcl::ParticleTracker tracker;

  Answer result;
  Answer shown;
};

PhPclParticleTrackerNode::PhPclParticleTrackerNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Particle Tracker");
  addInput("reference", "pointCloud");
  addInput("reset", "exec");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("pointCloud", "pointCloud");
  addOutput("particles", "pointCloud");
  addOutput("tracking", "bool");
  addOutput("milliseconds", "number");
}

PhPclParticleTrackerNode::~PhPclParticleTrackerNode() = default;

bool PhPclParticleTrackerNode::wantsRun() {
  // A new reference, new settings or a reset: start over with the next run.
  PhGraphPort *reference = findInput("reference");
  const auto shape =
      reference ? reference->value().getAs<PhPointCloud>() : nullptr;
  if (shape.get() != _impl->lastReference) {
    _impl->lastReference = shape.get();
    _impl->restart = true;
  }
  if (PhGraphPort *reset = findInput("reset")) {
    // What was there when it started is not a pulse.
    if (_impl->resetSeen && reset->revision() != _impl->lastReset)
      _impl->restart = true;
    _impl->lastReset = reset->revision();
    _impl->resetSeen = true;
  }
  if (getPropertyRevision() != _impl->lastRevision) {
    _impl->lastRevision = getPropertyRevision();
    _impl->restart = true;
  }
  return _impl->restart;
}

bool PhPclParticleTrackerNode::snapshot(
    const std::shared_ptr<const PhPointCloud> &cloud) {
  PhGraphPort *reference = findInput("reference");
  _impl->input = cloud;
  _impl->reference =
      reference ? reference->value().getAs<PhPointCloud>() : nullptr;
  _impl->settings = settings;
  _impl->startOver = _impl->restart;
  _impl->restart = false;
  return true;
}

void PhPclParticleTrackerNode::compute() {
  if (_impl->startOver) {
    if (_impl->reference)
      _impl->tracker.setReference(*_impl->reference, _impl->settings);
    else
      _impl->tracker.setReference(PhPointCloud(), _impl->settings);
  }
  Answer answer;
  answer.tracking = _impl->tracker.track(*_impl->input);
  if (answer.tracking) {
    answer.position = _impl->tracker.position();
    answer.rotation = _impl->tracker.rotationDegreesYXZ();
    answer.placed =
        std::make_shared<PhPointCloud>(_impl->tracker.placedReference());
    answer.particles =
        std::make_shared<PhPointCloud>(_impl->tracker.particles());
  }
  _impl->result = std::move(answer);
  _impl->input.reset();
  _impl->reference.reset();
}

void PhPclParticleTrackerNode::adopt() {
  _impl->shown = std::move(_impl->result);
}

void PhPclParticleTrackerNode::publish() {
  const Answer &a = _impl->shown;
  findOutput("position")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(a.position)));
  findOutput("rotation")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(a.rotation)));
  findOutput("pointCloud")
      ->setValue(a.placed ? PhVariant(a.placed) : PhVariant());
  findOutput("particles")
      ->setValue(a.particles ? PhVariant(a.particles) : PhVariant());
  findOutput("tracking")->setValue(a.tracking);
  findOutput("milliseconds")->setValue(lastMilliseconds());
}

void PhPclParticleTrackerNode::clear() {
  _impl->shown = {};
  _impl->lastReference = nullptr;
  _impl->lastRevision = ~uint64_t(0);
  _impl->restart = true;
}

#define PH_TRACKER_FLOAT(name, member, low, step, text)                        \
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
  using N = PhPclParticleTrackerNode;
  PhType<N>("PclParticleTrackerNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhPclAsyncNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Particle Tracker"))
      .property(
          "particles", [](const N &n) { return n.settings.particles; },
          [](N &n, int v) {
            n.settings.particles = std::max(1, v);
            n.noteSetting("particles");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Poses weighed at first. More follows faster movement, and takes "
            "longer.")
      .property(
          "largestParticles",
          [](const N &n) { return n.settings.largestParticles; },
          [](N &n, int v) {
            n.settings.largestParticles = std::max(1, v);
            n.noteSetting("largestParticles");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "The most it uses while it is unsure.")
      .PH_TRACKER_FLOAT("leafSize", leafSize, 0.0f, 0.001f,
                        "Metres between the points both clouds are thinned "
                        "to. 0 keeps them all.")
      .PH_TRACKER_FLOAT("positionNoise", positionNoise, 0.0f, 0.001f,
                        "Metres a pose moves at random each step: about how "
                        "far the shape can go in one.")
      .PH_TRACKER_FLOAT("rotationNoise", rotationNoise, 0.0f, 0.5f,
                        "Degrees a pose turns at random each step.")
      .PH_TRACKER_FLOAT("fitDistance", fitDistance, 0.0001f, 0.001f,
                        "Metres from a point of the cloud that a point of the "
                        "shape still fits.");
}
#undef PH_TRACKER_FLOAT
