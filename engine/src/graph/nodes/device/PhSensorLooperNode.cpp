#include "graph/nodes/device/PhSensorLooperNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorLooperResource.hpp"

#include <algorithm>
#include <utility>

namespace {

// A take goes on for so many steps after it was let go of. The letting go is in
// it then, whichever of this node and the one that publishes it comes first,
// and for long enough that a graph that looks once a step sees it before the
// take begins anew. Without, what was held would be held for good.
constexpr int kStepsAfter = 3;

} // namespace

struct PhSensorLooperNode::Impl {
  PhRef<PhSensorLooperResource> looper;
  PhStatus status;
  // A pulse is an arrival, not a value.
  uint64_t pressSeen = 0;
  uint64_t liveSeen = 0;
  bool wasHeld = false;
  int stepsLeft = 0;        // of a take that was let go of
  bool isRecording = false; // begun here

  explicit Impl(PhSensorLooperNode *node) : status(node) {}
};

PhSensorLooperNode::PhSensorLooperNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Sensor Looper");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("press");
  addInput("hold", "bool");
  addExecInput("live");
  addOutput("recording", "bool");
  addOutput("playing", "bool");
  addOutput("phase", "number");
  _impl->status.info("Choose a Sensor Looper asset.");
}

PhSensorLooperNode::~PhSensorLooperNode() = default;

PhRef<PhSensorLooperResource> PhSensorLooperNode::looper() const {
  return _impl->looper;
}
void PhSensorLooperNode::setLooper(PhRef<PhSensorLooperResource> looper) {
  if (_impl->looper.shared() == looper.shared())
    return;
  onStop();
  _impl->looper = looper.shared();
  notifyPropertyChanged("looper");
}

PhDiagnostic PhSensorLooperNode::status() const { return _impl->status.get(); }

void PhSensorLooperNode::onStart() {
  _impl->pressSeen = findInput("press")->revision();
  _impl->liveSeen = findInput("live")->revision();
  _impl->wasHeld = false;
  _impl->stepsLeft = 0;
}

// A recording nobody can end any more ends here.
void PhSensorLooperNode::onStop() {
  if (const auto looper = _impl->looper.shared();
      looper && _impl->isRecording && looper->isRecording())
    looper->play();
  _impl->isRecording = false;
}

void PhSensorLooperNode::process() {
  const auto arrived = [&](const char *pin, uint64_t &seen) {
    const uint64_t revision = findInput(pin)->revision();
    return std::exchange(seen, revision) != revision;
  };
  const bool isPressed = arrived("press", _impl->pressSeen);
  const bool toLive = arrived("live", _impl->liveSeen);
  const bool isHeld = findInput("hold")->value().toBool();
  const bool holdChanged = std::exchange(_impl->wasHeld, isHeld) != isHeld;

  const auto looper = _impl->looper.shared();
  if (looper) {
    const bool wasRecording = looper->isRecording();
    if (toLive || isPressed) {
      _impl->stepsLeft = 0;
      toLive ? looper->goLive() : looper->press();
    } else if (holdChanged && isHeld) {
      if (std::exchange(_impl->stepsLeft, 0) > 0)
        looper->play(); // that was the one before
      looper->record();
    } else if (holdChanged && wasRecording) {
      _impl->stepsLeft = kStepsAfter;
    } else if (_impl->stepsLeft > 0 && --_impl->stepsLeft == 0) {
      looper->setRecording(false);
    }
    if (const bool now = looper->isRecording(); now != wasRecording)
      _impl->isRecording = now;
    _impl->status.report(looper->status());
  } else {
    _impl->status.info("Choose a Sensor Looper asset.");
  }
  findOutput("recording")->setValue(PhVariant(looper && looper->isRecording()));
  const bool isPlaying = looper && looper->isPlaying();
  findOutput("playing")->setValue(PhVariant(isPlaying));
  const double length = isPlaying ? looper->duration() : 0.0;
  findOutput("phase")->setValue(PhVariant(
      length > 0.0 ? std::clamp(looper->position() / length, 0.0, 1.0) : 0.0));
}

PH_REGISTRATION {
  PhType<PhSensorLooperNode>("SensorLooperNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Sensor Looper")
      .typeMeta(
          PhMeta::Description,
          "The pedals of a Sensor Looper asset. press records, then plays what "
          "was recorded round and round, then records anew. hold records for "
          "as long as it is true, such as Touch's held, and plays after. live "
          "is the device itself again.")
      .property("looper", &PhSensorLooperNode::looper,
                &PhSensorLooperNode::setLooper)
      .meta(PhMeta::Description,
            "The asset. Sensor nodes read it by their device.")
      .readOnlyProperty("status", &PhSensorLooperNode::status);
}
