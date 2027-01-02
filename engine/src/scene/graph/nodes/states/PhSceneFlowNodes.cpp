#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/graph/PhSceneFlow.hpp"
#include "scene/graph/nodes/states/PhFlowSceneNode.hpp"

#include <algorithm>
#include <cmath>

namespace {

std::string projectScenes(const std::string &butFlow) {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  if (!director)
    return {};
  const std::string scenes = director->sceneOptions();
  const std::string flows = director->flowOptions(butFlow);
  return scenes + (scenes.empty() || flows.empty() ? "" : "\n") + flows;
}

void put(PhGraphNode &node, const char *name, PhVariant value) {
  if (auto *port = node.findOutput(name); port && !(port->value() == value))
    port->setValue(std::move(value));
}

// Whether a pulse came into it since it was `seen` last.
bool isFired(const PhGraphNode &node, const char *input, uint64_t &seen) {
  const uint64_t now = node.findInput(input)->revision();
  return std::exchange(seen, now) != now;
}

} // namespace

// ── What they have in common ────────────────────────────────────────────────

// Said aloud: the canvas looks at a node again as a property of it changes.
void PhSceneFlowPart::setStatus(PhDiagnostic status) {
  if (_status == status)
    return;
  _status = std::move(status);
  statusChanged();
}

// Run by a pulse, or by its button, and by nothing else.
PhSceneFlowNode::PhSceneFlowNode(const std::string &name) : PhGraphNode(name) {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

void PhSceneFlowNode::onStart() {
  PhGraphNode::onStart();
  ask(false);
}

// ── Scenes that play together ───────────────────────────────────────────────

PhSceneSetNode::PhSceneSetNode(const std::string &name)
    : PhContainerNode(name, /*hasFaces=*/false) {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

void PhSceneSetNode::onStart() {
  PhContainerNode::onStart();
  ask(false);
}

std::string PhSceneSetNode::contentsFamily() const {
  return PhSceneFlow::kInsideFamily;
}

void PhSceneSetNode::setScenes(const std::vector<std::string> &scenes) {
  if (_scenes == scenes)
    return;
  _scenes = scenes;
  notifyPropertyChanged("scenes");
}

std::string PhSceneSetNode::sceneOptions() const {
  return projectScenes(_ownFlow);
}

std::vector<std::string> PhSceneSetNode::allScenes() const {
  std::vector<std::string> all;
  const auto add = [&](const std::string &id) {
    if (!id.empty() && std::ranges::find(all, id) == all.end())
      all.push_back(id);
  };
  std::ranges::for_each(_scenes, add);
  for (PhGraphNode *node : container().nodes())
    if (const auto *scene = dynamic_cast<const PhFlowSceneNode *>(node))
      add(scene->sceneAsset());
  return all;
}

// ── Flow Start ──────────────────────────────────────────────────────────────

PhSceneFlowStartNode::PhSceneFlowStartNode() : PhSceneFlowNode("Flow Start") {
  // No button: what begins the flow is the flow.
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecOutput("started");
  addExecOutput("failed");
}

void PhSceneFlowStartNode::setResume(PhSceneResume resume) {
  if (_resume == resume)
    return;
  _resume = resume;
  notifyPropertyChanged("resume");
}

void PhSceneFlowStartNode::setLog(bool isLogged) {
  if (_isLogged == isLogged)
    return;
  _isLogged = isLogged;
  notifyPropertyChanged("log");
}

// ── Scene State ─────────────────────────────────────────────────────────────

PhSceneStateNode::PhSceneStateNode() : PhSceneSetNode("Scene State") {
  addExecInput("enter");
  addExecInput("prepare");
  addExecOutput("onward");
  addExecOutput("entered");
  addExecOutput("done");
  addExecOutput("left");
  addExecOutput("failed");
  addOutput("active", "bool");
  addOutput("seconds", "number");
  addOutput("error", "string");
}

// Its button, which is no pulse, has it on.
void PhSceneStateNode::process() {
  const bool isEntered = isFired(*this, "enter", _seenEnter);
  _isPrepareAsked |= isFired(*this, "prepare", _seenPrepare);
  if (isEntered || !_isPrepareAsked)
    PhSceneSetNode::process();
}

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
  return director ? director->pictureOptions(allScenes()) : std::string();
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
  PhSceneSetNode::onStart();
  _isPrepareAsked = false;
  show(false, 0.0, {});
}

// ── Scene Take ──────────────────────────────────────────────────────────────

PhSceneTakeNode::PhSceneTakeNode() : PhSceneFlowNode("Scene Take") {
  addExecInput("take");
  addExecInput("letGo");
}

void PhSceneTakeNode::process() {
  const bool isTaken = isFired(*this, "take", _seenTake);
  _isLetGoAsked = isFired(*this, "letGo", _seenLetGo) && !isTaken;
  if (!_isLetGoAsked)
    PhSceneFlowNode::process();
}

void PhSceneTakeNode::onStart() {
  PhSceneFlowNode::onStart();
  _isLetGoAsked = false;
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
  if (!isFired(*this, "from", _seenFrom))
    PhSceneFlowNode::process();
}

// ── Always On ───────────────────────────────────────────────────────────────

PhAlwaysOnNode::PhAlwaysOnNode() : PhSceneSetNode("Always On") {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
}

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

  PhType<PhSceneSetNode>("SceneSetNode")
      .module("SceneGraph")
      .base<PhContainerNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::GraphFamily, PhSceneFlow::kFamily)
      .readOnlyProperty("status", &PhSceneSetNode::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What is wrong with it, or how it is doing while the flow plays.")
      .property("scenes", &PhSceneSetNode::scenes, &PhSceneSetNode::setScenes)
      .meta(PhMeta::Widget, "asset")
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description,
            "The scenes, by the ids of their assets. Of a Scene State, the "
            "first is the one it is over with, and one the next state has as "
            "well just goes on. A scene that a Scene node in it names plays "
            "as well. Another Scene Flow can be one of them: it begins and "
            "ends with the state.")
      .method("sceneOptions", &PhSceneSetNode::sceneOptions)
      .meta(PhMeta::ReadOnly);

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
          "to a state the show can always fall back on.")
      .property("resume", &PhSceneFlowStartNode::resume,
                &PhSceneFlowStartNode::setResume)
      .meta(PhMeta::Description,
            "Whether the project, started on a machine as an application or by "
            "the runtime, begins with the state it was in last. Never: with "
            "`started`. AfterFailure: if it was not stopped but went with the "
            "machine, as in a power cut. Always: after a stop as well. Two "
            "times at most with one that does not last a minute.")
      .property("log", &PhSceneFlowStartNode::log,
                &PhSceneFlowStartNode::setLog)
      .meta(PhMeta::Description,
            "Whether every state that comes on or fails is written down with "
            "the time, and how long the one before was on: a CSV file for "
            "each month in this machine's data folder, under scene-flows.");

  PhType<PhSceneStateNode>("SceneStateNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneSetNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Scene State")
      .typeMeta(
          PhMeta::Description,
          "The scenes that play while this state is on. A pulse into `enter` "
          "has it on next: the state before stays on until this one is ready. "
          "One into `prepare` has it ready and waiting: a Program layer that "
          "shows the Preview has its picture, and `enter` or a Scene Take has "
          "it on. "
          "`onward` goes to the Scene Transitions that lead on from it. "
          "`done` fires when the timelines of its first scene that do not "
          "loop have come to their end. Inside it, Scene nodes wired to each "
          "other say which picture of one scene another draws with.")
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
            "first canvas, or else the camera they are seen through. What is "
            "wired to a Program node inside counts before this.")
      .readOnlyProperty("isActive", &PhSceneStateNode::isActive)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "Whether the state is on.")
      .method("pictureOptions", &PhSceneStateNode::pictureOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhSceneTakeNode>("SceneTakeNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Scene Take")
      .typeMeta(PhMeta::Description,
                "`take` has the state on that a pulse into its `prepare` made "
                "ready, whichever that is; `letGo` lets go of it. Nothing "
                "happens when none was.");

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
      .base<PhSceneSetNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::Label, "Always On")
      .typeMeta(PhMeta::Description,
                "Scenes that play with every state, from the first one on: "
                "what measures, what is heard all along, what several states "
                "draw with. The wires inside it hold in every state, where the "
                "state has none to the same input.");
}
