#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/graph/PhSceneFlow.hpp"

#include <algorithm>
#include <cmath>

namespace {

std::string projectScenes() {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  return director ? director->sceneOptions() : std::string();
}

void put(PhGraphNode &node, const char *name, PhVariant value) {
  if (auto *port = node.findOutput(name); port && !(port->value() == value))
    port->setValue(std::move(value));
}

} // namespace

// ── What they have in common ────────────────────────────────────────────────

// Run by a pulse, or by its button, and by nothing else.
PhSceneFlowNode::PhSceneFlowNode(const std::string &name) : PhGraphNode(name) {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

// Said aloud: the canvas looks at a node again as a property of it changes.
void PhSceneFlowNode::setStatus(PhDiagnostic status) {
  if (_status == status)
    return;
  _status = std::move(status);
  notifyPropertyChanged("status");
}

void PhSceneFlowNode::onStart() {
  PhGraphNode::onStart();
  _asked = false;
}

// ── Flow Start ──────────────────────────────────────────────────────────────

PhSceneFlowStartNode::PhSceneFlowStartNode() : PhSceneFlowNode("Flow Start") {
  // No button: what begins the flow is the flow.
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecOutput("started");
  addExecOutput("failed");
}

// ── Scene State ─────────────────────────────────────────────────────────────

PhSceneStateNode::PhSceneStateNode() : PhSceneFlowNode("Scene State") {
  addExecInput("enter");
  addExecOutput("onward");
  addExecOutput("entered");
  addExecOutput("done");
  addExecOutput("left");
  addExecOutput("failed");
  addOutput("active", "bool");
  addOutput("seconds", "number");
  addOutput("error", "string");
}

void PhSceneStateNode::setScenes(const std::vector<std::string> &scenes) {
  if (_scenes == scenes)
    return;
  _scenes = scenes;
  notifyPropertyChanged("scenes");
}

std::string PhSceneStateNode::sceneOptions() const { return projectScenes(); }

void PhSceneStateNode::setOnLeave(PhSceneLeave onLeave) {
  if (_onLeave == onLeave)
    return;
  _onLeave = onLeave;
  notifyPropertyChanged("onLeave");
}

void PhSceneStateNode::setPicture(const std::string &picture) {
  if (_picture == picture)
    return;
  _picture = picture;
  notifyPropertyChanged("picture");
}

std::string PhSceneStateNode::pictureOptions() const {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  return director ? director->pictureOptions(_scenes) : std::string();
}

void PhSceneStateNode::show(bool isActive, double seconds,
                            const std::string &error) {
  if (std::exchange(_isActive, isActive) != isActive)
    notifyPropertyChanged("isActive");
  put(*this, "active", PhVariant(isActive));
  put(*this, "seconds", PhVariant(seconds));
  put(*this, "error", PhVariant(error));
}

void PhSceneStateNode::onStart() {
  PhSceneFlowNode::onStart();
  show(false, 0.0, {});
}

// ── Scene Transition ────────────────────────────────────────────────────────

PhSceneTransitionNode::PhSceneTransitionNode()
    : PhSceneFlowNode("Scene Transition") {
  addExecInput("from");
  addExecInput("go");
  addExecOutput("to");
}
PhSceneTransitionNode::~PhSceneTransitionNode() = default;

void PhSceneTransitionNode::setWhen(PhSceneTransitionWhen when) {
  if (_when == when)
    return;
  _when = when;
  notifyPropertyChanged("when");
}

void PhSceneTransitionNode::setSeconds(double seconds) {
  seconds = std::isfinite(seconds) ? std::max(seconds, 0.0) : 0.0;
  if (_seconds == seconds)
    return;
  _seconds = seconds;
  notifyPropertyChanged("seconds");
}

template <typename T>
void PhSceneTransitionNode::set(T &value, const T &to, const char *name) {
  if (value == to)
    return;
  value = to;
  notifyPropertyChanged(name);
}

void PhSceneTransitionNode::setTransition(PhTransition transition) {
  set(_change.look.kind, transition, "transition");
}
void PhSceneTransitionNode::setDuration(double seconds) {
  if (std::isfinite(seconds))
    set(_change.duration, std::max(seconds, 0.0), "duration");
}
void PhSceneTransitionNode::setEasing(PhTweenEasing easing) {
  set(_change.easing, easing, "easing");
}
void PhSceneTransitionNode::setAngle(float degrees) {
  if (std::isfinite(degrees))
    set(_change.look.angle, degrees, "angle");
}
void PhSceneTransitionNode::setSoftness(float softness) {
  if (std::isfinite(softness))
    set(_change.look.softness, std::clamp(softness, 0.0f, 1.0f), "softness");
}
void PhSceneTransitionNode::setReverse(bool reverse) {
  set(_change.look.reverse, reverse, "reverse");
}
void PhSceneTransitionNode::setGrain(float pixels) {
  if (std::isfinite(pixels))
    set(_change.look.grain, std::clamp(pixels, 1.0f, 4096.0f), "grain");
}
void PhSceneTransitionNode::setTiles(int down) {
  set(_change.look.tiles, std::clamp(down, 1, 256), "tiles");
}
void PhSceneTransitionNode::setColor(const PhColor &color) {
  set(_change.look.color, color, "color");
}
PhRef<PhTextureResource> PhSceneTransitionNode::pattern() const {
  return _pattern.shared();
}
void PhSceneTransitionNode::setPattern(PhRef<PhTextureResource> pattern) {
  if (_pattern.shared() == pattern.shared())
    return;
  _pattern = pattern.shared();
  notifyPropertyChanged("pattern");
}
void PhSceneTransitionNode::setSoundFollows(bool follows) {
  set(_soundFollows, follows, "soundFollows");
}
void PhSceneTransitionNode::setSoundDuration(double seconds) {
  if (std::isfinite(seconds))
    set(_soundDuration, std::max(seconds, 0.0), "soundDuration");
}

bool PhSceneTransitionNode::hasAngle() const {
  return phTransitionHasAngle(transition());
}
bool PhSceneTransitionNode::hasEdge() const {
  return phTransitionHasEdge(transition());
}
bool PhSceneTransitionNode::hasReverse() const {
  return phTransitionHasReverse(transition());
}

PhSceneChange PhSceneTransitionNode::change() const {
  PhSceneChange all = _change;
  if (transition() == PhTransition::Pattern)
    all.pattern = _pattern.shared();
  if (!_soundFollows)
    all.soundDuration = _soundDuration;
  return all;
}

void PhSceneTransitionNode::process() {
  const uint64_t from = findInput("from")->revision();
  if (std::exchange(_seenFrom, from) == from)
    PhSceneFlowNode::process();
}

// ── Always On ───────────────────────────────────────────────────────────────

PhAlwaysOnNode::PhAlwaysOnNode() : PhSceneFlowNode("Always On") {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
}

void PhAlwaysOnNode::setScenes(const std::vector<std::string> &scenes) {
  if (_scenes == scenes)
    return;
  _scenes = scenes;
  notifyPropertyChanged("scenes");
}

std::string PhAlwaysOnNode::sceneOptions() const { return projectScenes(); }

PH_REGISTRATION {
  PhEnum<PhSceneTransitionWhen>("SceneTransitionWhen")
      .module("SceneGraph")
      .value("Fired", PhSceneTransitionWhen::Fired)
      .value("Finished", PhSceneTransitionWhen::Finished)
      .value("After", PhSceneTransitionWhen::After);

  PhType<PhSceneFlowNode>("SceneFlowNode")
      .module("SceneGraph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::GraphFamily, PhSceneFlow::kFamily)
      .readOnlyProperty("status", &PhSceneFlowNode::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What is wrong with it, or how it is doing while the flow plays.");

  PhType<PhSceneFlowStartNode>("SceneFlowStartNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Flow Start")
      .typeMeta(
          PhMeta::Description,
          "Where the flow begins: wire `started` to the first state. `failed` "
          "fires when a state could not be entered, or a scene that is on no "
          "longer answers, unless that state's own `failed` is wired: wire it "
          "to a state the show can always fall back on.");

  PhType<PhSceneStateNode>("SceneStateNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Scene State")
      .typeMeta(
          PhMeta::Description,
          "The scenes that play while this state is on. A pulse into `enter` "
          "has it on next: the state before stays on until this one is ready. "
          "`onward` goes to the Scene Transitions that lead on from it. "
          "`done` fires when the timelines of its first scene that do not "
          "loop have come to their end.")
      .property("scenes", &PhSceneStateNode::scenes,
                &PhSceneStateNode::setScenes)
      .meta(PhMeta::Widget, "asset")
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description,
            "The scenes, by the ids of their assets. The first is the one the "
            "state is over with. One the next state has as well just goes on.")
      .property("onLeave", &PhSceneStateNode::onLeave,
                &PhSceneStateNode::setOnLeave)
      .meta(PhMeta::Description,
            "What becomes of them as another state takes over. Stop: kept "
            "open, and played from the beginning the next time. Pause: kept "
            "where they are, and played on from there. Close: closed, which "
            "gives back their memory and takes longer to come back to.")
      .property("picture", &PhSceneStateNode::picture,
                &PhSceneStateNode::setPicture)
      .meta(PhMeta::OptionsMethod, "pictureOptions")
      .meta(PhMeta::Description,
            "What a Program layer shows of the state: a canvas or a camera of "
            "its scenes, of those that are open to choose from. Empty: their "
            "first canvas, or else the camera they are seen through.")
      .readOnlyProperty("isActive", &PhSceneStateNode::isActive)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "Whether the state is on.")
      .method("sceneOptions", &PhSceneStateNode::sceneOptions)
      .meta(PhMeta::ReadOnly)
      .method("pictureOptions", &PhSceneStateNode::pictureOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhSceneTransitionNode>("SceneTransitionNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Scene Transition")
      .typeMeta(
          PhMeta::Description,
          "A way from one state to another, open only while the first is on. "
          "Wire the state's `onward` to `from` -- several states' if it leads "
          "from each of them, none if from any -- and `to` to the other's "
          "`enter`. A pulse into `go` takes it. How the picture goes over is "
          "seen where a Program layer shows it; what a scene puts out itself "
          "is cut.")
      .property("when", &PhSceneTransitionNode::when,
                &PhSceneTransitionNode::setWhen)
      .meta(PhMeta::Description,
            "What takes it beside a pulse into `go`. Fired: nothing else. "
            "Finished: the timelines of the state's first scene have come to "
            "their end. After: the state has been on for `seconds`.")
      .property("seconds", &PhSceneTransitionNode::seconds,
                &PhSceneTransitionNode::setSeconds)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::EditorVisibleWhen, "isTimed")
      .property("transition", &PhSceneTransitionNode::transition,
                &PhSceneTransitionNode::setTransition)
      .meta(PhMeta::Description,
            "How the picture of the one state gives way to the other's. Both "
            "play until it is over.")
      .property("duration", &PhSceneTransitionNode::duration,
                &PhSceneTransitionNode::setDuration)
      .meta(PhMeta::EditorVisibleWhen, "isMixed")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .property("easing", &PhSceneTransitionNode::easing,
                &PhSceneTransitionNode::setEasing)
      .meta(PhMeta::EditorVisibleWhen, "isMixed")
      .property("angle", &PhSceneTransitionNode::angle,
                &PhSceneTransitionNode::setAngle)
      .meta(PhMeta::EditorVisibleWhen, "hasAngle")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Which way it goes: 0 to the right, 90 up.")
      .property("pattern", &PhSceneTransitionNode::pattern,
                &PhSceneTransitionNode::setPattern)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Pattern)
      .meta(PhMeta::Description,
            "The picture whose brightness is the order, its dark places first.")
      .property("softness", &PhSceneTransitionNode::softness,
                &PhSceneTransitionNode::setSoftness)
      .meta(PhMeta::EditorVisibleWhen, "hasEdge")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the edge between the two is, 1 being all of the "
            "picture.")
      .property("reverse", &PhSceneTransitionNode::reverse,
                &PhSceneTransitionNode::setReverse)
      .meta(PhMeta::EditorVisibleWhen, "hasReverse")
      .meta(PhMeta::Description, "What would change last changes first.")
      .property("grain", &PhSceneTransitionNode::grain,
                &PhSceneTransitionNode::setGrain)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Dissolve)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 4096.0)
      .meta(PhMeta::Description, "How wide what changes at once is.")
      .property("tiles", &PhSceneTransitionNode::tiles,
                &PhSceneTransitionNode::setTiles)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Tiles)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description, "How many there are down the picture.")
      .property("color", &PhSceneTransitionNode::color,
                &PhSceneTransitionNode::setColor)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Dip)
      .meta(PhMeta::Description, "What it goes through.")
      .property("soundFollows", &PhSceneTransitionNode::soundFollows,
                &PhSceneTransitionNode::setSoundFollows)
      .meta(PhMeta::Description,
            "Whether the sound of the scenes that go fades out, and of those "
            "that come in, for as long as the picture takes. A scene that is "
            "in both states is heard on as it is.")
      .property("soundDuration", &PhSceneTransitionNode::soundDuration,
                &PhSceneTransitionNode::setSoundDuration)
      .meta(PhMeta::EditorVisibleWhen, "hasOwnSound")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long the sound takes instead.")
      .readOnlyProperty("isMixed", &PhSceneTransitionNode::isMixed)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasAngle", &PhSceneTransitionNode::hasAngle)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasEdge", &PhSceneTransitionNode::hasEdge)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasReverse", &PhSceneTransitionNode::hasReverse)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasOwnSound", &PhSceneTransitionNode::hasOwnSound)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("isTimed", &PhSceneTransitionNode::isTimed)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient);

  PhType<PhAlwaysOnNode>("AlwaysOnNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Always On")
      .typeMeta(PhMeta::Description,
                "Scenes that play with every state, from the first one on: "
                "what measures, what is heard all along, what several states "
                "draw with.")
      .property("scenes", &PhAlwaysOnNode::scenes, &PhAlwaysOnNode::setScenes)
      .meta(PhMeta::Widget, "asset")
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description, "The scenes, by the ids of their assets.")
      .method("sceneOptions", &PhAlwaysOnNode::sceneOptions)
      .meta(PhMeta::ReadOnly);
}
