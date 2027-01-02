#include "scene/graph/PhSceneFlow.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/flow/PhWirelessNodes.hpp"
#include "graph/nodes/graph/PhCommentNode.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/graph/nodes/states/PhFlowSceneNode.hpp"
#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

// What is less than this apart, in seconds, is at once.
constexpr double kSameMoment = 1e-6;
// How often what the graph says is looked at again while it plays.
constexpr double kReadEvery = 0.25;

using Ports = std::vector<PhGraphPort *>;

// Where the pulses of a graph go, as it steps (PhGraphExecutor): from node to
// node, through the edges of groups and from a Send to its Receives.
class Wires {
public:
  explicit Wires(const PhGraph &graph) {
    collect(graph.rootContainer());
    std::unordered_map<PhGraphPort *, Ports> wired;
    for (const PhGraphConnection *wire : _wires)
      if (wire->fromPort() && wire->toPort() && wire->fromPort()->isExec())
        wired[wire->fromPort()].push_back(wire->toPort());

    // What goes into the key comes out of these.
    std::unordered_map<PhGraphPort *, Ports> passes;
    for (PhGraphNode *node : _all)
      if (const auto *group = groupOf(node))
        for (const PhGraphInterfaceSlot &slot : group->interfaceSlots()) {
          PhGraphPort *outside = group->findPort(slot.externalPortId);
          PhGraphPort *inside = group->proxyPort(slot);
          if (!outside || !inside)
            continue;
          if (slot.direction == PhGraphPortDirection::Input)
            passes[outside].push_back(inside);
          else
            passes[inside].push_back(outside);
        }
    for (const auto &[receive, sends] : phWirelessLinks(_all))
      if (receive->pin()->isExec())
        for (const PhWirelessNode *send : sends)
          passes[send->pin()].push_back(receive->pin());

    for (PhGraphNode *node : _all) {
      if (groupOf(node) || dynamic_cast<PhWirelessNode *>(node) ||
          (node->parent() && dynamic_cast<PhGraphInterfaceNode *>(node)))
        continue;
      _nodes.push_back(node);
      for (PhGraphPort *output : node->outputs()) {
        if (!output->isExec())
          continue;
        Ports open = wired[output];
        std::ranges::reverse(open);
        std::unordered_set<PhGraphPort *> seen;
        while (!open.empty()) {
          PhGraphPort *port = open.back();
          open.pop_back();
          if (!seen.insert(port).second)
            continue;
          if (const auto it = passes.find(port); it != passes.end()) {
            for (PhGraphPort *out : it->second)
              open.insert(open.end(), wired[out].begin(), wired[out].end());
            continue;
          }
          _targets[output].push_back(port);
          _sources[port].push_back(output);
        }
      }
    }
  }

  // Those that are run, in the order they were made.
  const std::vector<PhGraphNode *> &nodes() const { return _nodes; }
  const Ports &targets(PhGraphPort *output) const {
    return at(_targets, output);
  }
  const Ports &sources(PhGraphPort *input) const { return at(_sources, input); }

private:
  std::vector<PhGraphNode *> _all;
  std::vector<PhGraphConnection *> _wires;
  std::vector<PhGraphNode *> _nodes;
  std::unordered_map<PhGraphPort *, Ports> _targets;
  std::unordered_map<PhGraphPort *, Ports> _sources;

  // What runs apart (a For Each) has steps of its own, and is a node here.
  static PhContainerNode *groupOf(PhGraphNode *node) {
    auto *group = dynamic_cast<PhContainerNode *>(node);
    return group && !group->runsApart() ? group : nullptr;
  }
  void collect(const PhGraphContainer &contents) {
    for (PhGraphNode *node : contents.nodes())
      _all.push_back(node);
    for (PhGraphConnection *wire : contents.connections())
      _wires.push_back(wire);
    for (PhGraphNode *node : contents.nodes())
      if (const auto *group = groupOf(node))
        collect(group->container());
  }
  static const Ports &at(const std::unordered_map<PhGraphPort *, Ports> &map,
                         PhGraphPort *port) {
    static const Ports none;
    const auto it = map.find(port);
    return it != map.end() ? it->second : none;
  }
};

// The states the pulses of `from` come to first, the nearest first.
std::vector<PhSceneStateNode *> statesAfter(const Wires &wires, Ports from) {
  std::vector<PhSceneStateNode *> states;
  std::unordered_set<PhGraphNode *> seen;
  for (size_t i = 0; i < from.size(); ++i)
    for (PhGraphPort *target : wires.targets(from[i])) {
      PhGraphNode *node = target->node();
      auto *state = dynamic_cast<PhSceneStateNode *>(node);
      // To make it ready is not to come to it.
      if (!node || (state && target != state->findInput("enter")) ||
          !seen.insert(node).second)
        continue;
      if (state)
        states.push_back(state);
      else
        for (PhGraphPort *output : node->outputs())
          if (output->isExec())
            from.push_back(output);
    }
  return states;
}

Ports outputsNamed(const PhGraphNode &node,
                   std::initializer_list<const char *> names) {
  Ports ports;
  for (const char *name : names)
    if (PhGraphPort *port = node.findOutput(name))
      ports.push_back(port);
  return ports;
}

// A pulse could come to these: followed from where something can begin. Loops
// of states nothing leads into are not among them.
std::unordered_set<const PhGraphNode *> reached(const Wires &wires) {
  std::unordered_set<const PhGraphNode *> found;
  const auto isFed = [&](PhGraphPort *input) {
    return std::ranges::any_of(
        wires.sources(input),
        [&](const PhGraphPort *from) { return found.contains(from->node()); });
  };
  const auto isReached = [&](const PhGraphNode &node) {
    if (dynamic_cast<const PhSceneFlowStartNode *>(&node))
      return true;
    if (const auto *way = dynamic_cast<const PhSceneTransitionNode *>(&node))
      return (wires.sources(way->findInput("from")).empty() ||
              isFed(way->findInput("from"))) &&
             (way->when() != PhSceneTransitionWhen::Fired ||
              isFed(way->findInput("go")));
    if (const auto *state = dynamic_cast<const PhSceneStateNode *>(&node))
      return isFed(state->findInput("enter")) ||
             isFed(state->findInput("prepare"));
    // Of any other kind: it may fire of its own accord, unless pulses are what
    // it is run by.
    bool isWired = false;
    for (PhGraphPort *input : node.inputs())
      if (input->isExec() && !wires.sources(input).empty()) {
        isWired = true;
        if (isFed(input))
          return true;
      }
    return !isWired;
  };
  for (bool isMore = true; isMore;) {
    isMore = false;
    for (const PhGraphNode *node : wires.nodes())
      if (!found.contains(node) && isReached(*node)) {
        found.insert(node);
        isMore = true;
      }
  }
  return found;
}

bool isWrong(const PhDiagnostic &status) {
  return status.severity == PhSeverity::Warning ||
         status.severity == PhSeverity::Error;
}

PhSceneDirector *director() {
  return PhEngine::instance().findSubsystem<PhSceneDirector>();
}

// What is wrong with the scenes a node names; an empty message for nothing.
// `own`: the asset the flow is.
PhDiagnostic checkScenes(const std::vector<std::string> &scenes,
                         const std::string &own) {
  const PhSceneDirector *all = director();
  for (const std::string &id : scenes) {
    const auto asset = all ? all->findSceneAsset(id) : std::nullopt;
    if (all && !asset)
      return PhDiagnostic::error("A scene of it is not in the project.");
    if (asset && id == own)
      return PhDiagnostic::error("It cannot have the flow it is in.");
  }
  return PhDiagnostic::ok("");
}

// What a node of a kind that only goes into a state, or an Always On, does.
bool goesInside(const PhGraphNode &node) {
  return dynamic_cast<const PhFlowSceneNode *>(&node) ||
         dynamic_cast<const PhFlowProgramNode *>(&node);
}

using Blame = std::function<void(const PhGraphNode &, PhDiagnostic)>;

// What the nodes in a state say: the wires from scene to scene, and the picture
// that is wired to a Program.
struct Inside {
  std::vector<PhSceneWire> wires;
  std::string picture;
};
Inside readInside(const PhSceneSetNode &set, const std::string &own,
                  const Blame &blame) {
  Inside inside;
  const PhSceneDirector *all = director();
  for (PhGraphNode *node : set.container().nodes()) {
    if (auto *scene = dynamic_cast<PhFlowSceneNode *>(node)) {
      if (scene->sceneAsset().empty()) {
        blame(*scene, PhDiagnostic::warning("Choose a scene."));
        continue;
      }
      blame(*scene, checkScenes({scene->sceneAsset()}, own));
      if (!all)
        continue;
      if (const auto asset = all->findSceneAsset(scene->sceneAsset());
          asset && asset->isFlow) {
        blame(*scene, PhDiagnostic::warning(
                          "A Scene Flow has no pictures to wire. Name it in "
                          "`scenes`: what it shows is the state's picture."));
        continue;
      }
      if (const PhScenePins now = all->pinsOf(scene->sceneAsset()); now.isKnown)
        scene->follow(now.pins);
      if (!scene->absentPins().empty()) {
        std::string names;
        for (const std::string &name : scene->absentPins())
          names += (names.empty() ? "" : ", ") + name;
        blame(*scene,
              PhDiagnostic::warning("The scene no longer has: " + names +
                                    ". Move or remove what is wired there."));
      }
    } else if (dynamic_cast<PhFlowProgramNode *>(node)) {
      if (!dynamic_cast<const PhSceneStateNode *>(&set))
        blame(*node, PhDiagnostic::warning(
                         "It does nothing in here: what a Program layer shows "
                         "is a state's."));
    } else if (!dynamic_cast<PhCommentNode *>(node)) {
      blame(*node, PhDiagnostic::warning(
                       "It does nothing in here: a state has Scene nodes in "
                       "it, and is not run."));
    }
  }

  for (const PhGraphConnection *wire : set.container().connections()) {
    const PhGraphPort *from = wire->fromPort();
    const PhGraphPort *to = wire->toPort();
    const auto *giver =
        from ? dynamic_cast<PhFlowSceneNode *>(from->node()) : nullptr;
    const PhFlowScenePin *given = giver ? giver->pinOf(*from) : nullptr;
    if (!given || giver->sceneAsset().empty() || !to)
      continue;
    if (dynamic_cast<PhFlowProgramNode *>(to->node())) {
      inside.picture = given->objectId;
      continue;
    }
    const auto *taker = dynamic_cast<PhFlowSceneNode *>(to->node());
    const PhFlowScenePin *taken = taker ? taker->pinOf(*to) : nullptr;
    if (!taken || taker->sceneAsset().empty())
      continue;
    if (taker->sceneAsset() == giver->sceneAsset()) {
      blame(*taker, PhDiagnostic::warning(
                        "\"" + taken->name +
                        "\" is wired to the scene itself, which cannot draw "
                        "with its own picture."));
      continue;
    }
    const bool isCanvas = given->kind == PhScenePinKind::Canvas;
    inside.wires.push_back(
        {.from = giver->sceneAsset(),
         .picture = {.canvasId = isCanvas ? given->objectId : std::string(),
                     .cameraId = isCanvas ? std::string() : given->objectId,
                     .label = giver->name() + " / " + given->name},
         .to = taker->sceneAsset(),
         .input = taken->objectId,
         .sync = taken->sync});
  }
  return inside;
}

} // namespace

struct PhSceneFlow::Impl {
  PhSceneFlowPlan plan;
  PhSceneFlowPlan previewed;
  // What read() found wrong, by node id, and the worst of it.
  std::map<std::string, PhDiagnostic> wrong;
  PhDiagnostic worst = PhDiagnostic::ok("");

  // What the nodes come to, as read() saw them; only good until the graph is
  // edited, so update() works by ids.
  struct Way {
    std::vector<std::string> from;
    bool isFromAny = false;
  };
  std::map<std::string, Way> ways;
  std::unordered_set<std::string> handlesFailure; // states
  std::unordered_set<std::string> refuge;         // states `failed` leads to

  // Of the play that is on.
  bool hasBegun = false;
  bool hasFired = false; // Flow Start
  std::string resumedAt; // the state it has on again instead
  double sinceRead = 0.0;
  uint64_t heard = 0;
  std::map<std::string, std::string> failures; // by state
  // Which stay a way was last taken in by itself: once in each.
  std::map<std::string, uint64_t> taken;
};

PhSceneFlow::PhSceneFlow() : _impl(std::make_unique<Impl>()) {
  graph().setExtraFamily(kFamily, kInsideFamily);
  // A file that is read replaces these (PhGraphArchive::loadGraph).
  auto *start = graph().addNode(std::make_shared<PhSceneFlowStartNode>());
  auto *state = graph().addNode(std::make_shared<PhSceneStateNode>());
  start->setPosition({0.0f, 0.0f});
  state->setPosition({320.0f, 0.0f});
  graph().connectByPortNames(start, "started", state, "enter");
}

// ⚠️ Here and not in the base's destructor: onSceneStop is this class's.
PhSceneFlow::~PhSceneFlow() {
  if (sceneState() != SceneState::Stopped)
    stop();
}

PhTypeInfo *PhSceneFlow::ownType() const {
  return PhTypeRegistry::getType<PhSceneFlow>();
}

PhSceneFlowPlan PhSceneFlow::read() {
  Impl &impl = *_impl;
  const Wires wires(graph());
  const auto isReached = reached(wires);
  PhSceneFlowPlan plan;
  impl.ways.clear();
  impl.wrong.clear();
  impl.handlesFailure.clear();
  impl.refuge.clear();
  impl.worst = PhDiagnostic::ok("");
  const Blame blame = [&](const PhGraphNode &node, PhDiagnostic what) {
    if (!isWrong(what) || impl.wrong.contains(node.id()))
      return;
    if (what.severity > impl.worst.severity) {
      impl.worst = what;
      impl.worst.message = node.name() + ": " + what.message;
    }
    impl.wrong[node.id()] = std::move(what);
  };

  const auto asset =
      director() ? director()->findSceneAssetOfScene(id()) : std::nullopt;
  const std::string own = asset ? asset->id : std::string();
  for (PhGraphNode *node : wires.nodes())
    if (auto *set = dynamic_cast<PhSceneSetNode *>(node))
      set->setOwnFlow(own);

  // States any of the ways from everywhere leads to.
  std::vector<PhSceneStateNode *> fromAny;
  for (PhGraphNode *node : wires.nodes())
    if (const auto *way = dynamic_cast<PhSceneTransitionNode *>(node)) {
      Impl::Way &known = impl.ways[way->id()];
      const Ports &from = wires.sources(way->findInput("from"));
      known.isFromAny = from.empty();
      for (const PhGraphPort *source : from)
        if (dynamic_cast<const PhSceneStateNode *>(source->node()))
          known.from.push_back(source->node()->id());
        else
          blame(*way, PhDiagnostic::warning(
                          "`from` takes the `onward` of states only."));
      const auto leadsTo = statesAfter(wires, outputsNamed(*way, {"to"}));
      if (known.isFromAny)
        fromAny.insert(fromAny.end(), leadsTo.begin(), leadsTo.end());
      // ⚠️ One wired to no state is from nowhere, which is not from any.
      if (known.isFromAny || !known.from.empty()) {
        PhSceneFlowWay &planned = plan.ways.emplace_back();
        planned.id = way->id();
        planned.from = known.from;
        for (const auto *state : leadsTo)
          planned.to.push_back(state->id());
        planned.change = way->change();
      }
      if (wires.targets(way->findOutput("to")).empty())
        blame(*way, PhDiagnostic::warning("It leads to no state: wire `to`."));
      else if (way->when() == PhSceneTransitionWhen::Fired &&
               wires.sources(way->findInput("go")).empty())
        blame(*way, PhDiagnostic::warning(
                        "Nothing takes it: wire something into `go`, or "
                        "choose another `when`."));
    }

  bool hasStart = false;
  for (PhGraphNode *node : wires.nodes()) {
    if (auto *start = dynamic_cast<PhSceneFlowStartNode *>(node)) {
      if (!std::exchange(hasStart, true)) {
        plan.resume = start->resume();
        plan.isLogged = start->log();
      }
      for (const auto *state :
           statesAfter(wires, outputsNamed(*start, {"failed"})))
        impl.refuge.insert(state->id());
      if (statesAfter(wires, outputsNamed(*start, {"started"})).empty())
        blame(*start,
              PhDiagnostic::warning(
                  "It leads to no state: wire `started` to the first."));
    } else if (const auto *state = dynamic_cast<PhSceneStateNode *>(node)) {
      PhSceneFlowState &planned = plan.states.emplace_back();
      planned.id = state->id();
      planned.name = state->name();
      planned.scenes = state->allScenes();
      planned.onLeave = state->onLeave();
      Inside inside = readInside(*state, own, blame);
      planned.picture =
          inside.picture.empty() ? state->picture() : inside.picture;
      planned.wires = std::move(inside.wires);
      auto next = statesAfter(
          wires, outputsNamed(*state, {"done", "onward", "entered"}));
      next.insert(next.end(), fromAny.begin(), fromAny.end());
      for (const auto *other : next)
        if (other != state &&
            std::ranges::find(planned.next, other->id()) == planned.next.end())
          planned.next.push_back(other->id());
      if (!wires.targets(state->findOutput("failed")).empty())
        impl.handlesFailure.insert(state->id());

      blame(*state, checkScenes(state->scenes(), own));
      if (!isReached.contains(state))
        blame(*state, PhDiagnostic::warning("Nothing leads to it."));
    } else if (const auto *always = dynamic_cast<PhAlwaysOnNode *>(node)) {
      blame(*always, checkScenes(always->scenes(), own));
      for (const std::string &id : always->allScenes())
        if (std::ranges::find(plan.alwaysOn, id) == plan.alwaysOn.end())
          plan.alwaysOn.push_back(id);
      std::ranges::move(readInside(*always, own, blame).wires,
                        std::back_inserter(plan.wires));
    }
  }
  // One that plays with every state is in a state's wiring for what it gives or
  // takes there: it is not the state's, to be what it shows or is over with.
  for (PhGraphNode *node : wires.nodes())
    if (const auto *state = dynamic_cast<PhSceneStateNode *>(node)) {
      const auto planned =
          std::ranges::find(plan.states, state->id(), &PhSceneFlowState::id);
      std::erase_if(planned->scenes, [&](const std::string &id) {
        return std::ranges::find(plan.alwaysOn, id) != plan.alwaysOn.end() &&
               std::ranges::find(state->scenes(), id) == state->scenes().end();
      });
    }
  if (!hasStart && !isWrong(impl.worst))
    impl.worst = PhDiagnostic::warning(
        "It has no Flow Start: nothing is on until something enters a state.");

  // In what runs apart they are seen by nobody.
  const std::unordered_set<PhGraphNode *> run(wires.nodes().begin(),
                                              wires.nodes().end());
  for (PhGraphNode *node : graph().allNodesRecursive()) {
    if (!dynamic_cast<PhSceneFlowPart *>(node))
      continue;
    if (goesInside(*node)) {
      if (!dynamic_cast<PhSceneSetNode *>(node->parent()))
        blame(*node, PhDiagnostic::warning(
                         "It does nothing out here: it goes inside a Scene "
                         "State or an Always On."));
    } else if (!run.contains(node)) {
      blame(*node, PhDiagnostic::warning(
                       "It does nothing in here: what it is in runs apart."));
    }
  }

  // How each is doing beside that.
  const auto info = hasBegun() ? director()->find(id()) : std::nullopt;
  // Whoever shows it had the time to say so.
  const bool isUnseen = info && !info->stateId.empty() && info->seconds > 1.0 &&
                        PhSceneProgram::viewersOf(id()).empty();
  for (PhGraphNode *node : graph().allNodesRecursive()) {
    auto *ours = dynamic_cast<PhSceneFlowPart *>(node);
    if (!ours)
      continue;
    if (const auto it = impl.wrong.find(node->id()); it != impl.wrong.end()) {
      ours->setStatus(it->second);
      continue;
    }
    const auto failure = impl.failures.find(node->id());
    if (const auto *way = dynamic_cast<PhSceneTransitionNode *>(node);
        way && way->isMixed() && isUnseen)
      ours->setStatus(PhDiagnostic::warning(
          "It is cut: no Program layer shows the flow. Put one on the canvas "
          "that goes out, in a scene that is always on."));
    else if (!dynamic_cast<PhSceneStateNode *>(node))
      ours->setStatus(PhDiagnostic::ok(""));
    else if (failure != impl.failures.end())
      ours->setStatus(PhDiagnostic::error("It failed: " + failure->second));
    else if (info && info->nextId == node->id())
      ours->setStatus(PhDiagnostic::info(info->phase == PhSceneFlowPhase::Ready
                                             ? "Ready to be taken."
                                             : "Being made ready."));
    else if (info && info->stateId == node->id())
      ours->setStatus(PhDiagnostic::ok("On."));
    else
      ours->setStatus(PhDiagnostic::info("Not on."));
  }
  return plan;
}

bool PhSceneFlow::hasBegun() const { return _impl->hasBegun && director(); }

PhDiagnostic PhSceneFlow::status() const {
  if (const auto info = hasBegun() ? director()->find(id()) : std::nullopt) {
    if (!info->problem.empty())
      return PhDiagnostic::error(info->problem);
    if (isWrong(_impl->worst))
      return _impl->worst;
    if (!info->nextId.empty())
      return PhDiagnostic::info("'" + info->next +
                                (info->phase == PhSceneFlowPhase::Ready
                                     ? "' is ready to be taken."
                                     : "' is being made ready."));
    return info->stateId.empty()
               ? PhDiagnostic::info("No state is on.")
               : PhDiagnostic::ok("'" + info->state + "' is on.");
  }
  return isWrong(_impl->worst) ? _impl->worst
                               : PhDiagnostic::info("It does not play.");
}

std::string PhSceneFlow::currentState() const {
  const auto info = hasBegun() ? director()->find(id()) : std::nullopt;
  return info ? info->state : std::string();
}

bool PhSceneFlow::goTo(const std::string &state) {
  return hasBegun() && director()->goTo(state, id());
}

void PhSceneFlow::previewExpressions() {
  PhGraphScene::previewExpressions();
  // What is wrong with it shows as it is edited.
  sayPreview(read());
}

void PhSceneFlow::sayPreview(PhSceneFlowPlan plan) {
  if (plan == _impl->previewed || !director())
    return;
  _impl->previewed = plan;
  director()->setPreview(id(), std::move(plan));
}

void PhSceneFlow::onSceneStart() {
  // Run by run there would be nobody to be in a state.
  if (execution() == PhGraphExecution::OneShot)
    setExecution(PhGraphExecution::Continuous);
  PhGraphScene::onSceneStart();
  Impl &impl = *_impl;
  impl.hasFired = false;
  impl.resumedAt.clear();
  impl.sinceRead = 0.0;
  impl.failures.clear();
  impl.taken.clear();
  impl.plan = read();
  if (auto *all = director()) {
    impl.heard = all->begin(id(), name(), impl.plan);
    impl.hasBegun = true;
  }
}

void PhSceneFlow::onSceneStop() {
  if (hasBegun())
    director()->end(id());
  _impl->hasBegun = false;
  PhGraphScene::onSceneStop();
  _impl->failures.clear();
  for (PhGraphNode *node : graph().allNodesRecursive())
    if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
      state->show(false, 0.0, {});
  sayPreview(read());
}

void PhSceneFlow::onSceneUpdate(double deltaTime) {
  Impl &impl = *_impl;
  if (!hasBegun()) {
    PhGraphScene::onSceneUpdate(deltaTime);
    return;
  }
  PhSceneDirector &all = *director();

  // Edited while it plays, it goes on as it is now.
  impl.sinceRead += deltaTime;
  const auto readAgain = [&] {
    impl.sinceRead = 0.0;
    if (PhSceneFlowPlan plan = read(); plan != impl.plan) {
      impl.plan = std::move(plan);
      all.setPlan(id(), impl.plan);
    }
  };
  if (impl.sinceRead >= kReadEvery)
    readAgain();

  const auto info = all.find(id()).value_or(PhSceneFlowInfo{});
  const auto events = all.eventsSince(id(), impl.heard);
  if (!events.empty())
    impl.heard = events.back().sequence;
  for (const PhSceneFlowEvent &event : events)
    if (event.kind == PhSceneFlowEventKind::Entered)
      impl.failures.erase(event.stateId);
    else if (event.kind != PhSceneFlowEventKind::Left &&
             event.kind != PhSceneFlowEventKind::Finished)
      impl.failures[event.stateId] = event.message;

  // ⚠️ Found anew each time: what a pulse runs may edit the graph.
  const auto each = [this]<typename Node>(std::type_identity<Node>,
                                          const auto &work) {
    for (PhGraphNode *node : graph().allNodesRecursive())
      if (auto *ours = dynamic_cast<Node *>(node))
        work(*ours);
  };
  const auto fire = [this](const std::string &nodeId, const char *output) {
    if (PhGraphNode *node = graph().findNodeRecursive(nodeId))
      node->trigger(output);
  };

  // What became of it, on the pins before anything is told of it.
  each(std::type_identity<PhSceneStateNode>{}, [&](PhSceneStateNode &state) {
    const bool isOn = state.id() == info.stateId;
    const auto failure = impl.failures.find(state.id());
    state.show(isOn, isOn ? info.seconds : 0.0,
               failure != impl.failures.end() ? failure->second
                                              : std::string());
  });
  std::vector<std::string> start;
  each(std::type_identity<PhSceneFlowStartNode>{},
       [&](const PhSceneFlowStartNode &node) { start.push_back(node.id()); });
  // ⚠️ Before what happened: the state it was to go on with may have failed by
  // now.
  if (const auto at = impl.hasFired ? std::nullopt : all.beginsAt(id())) {
    impl.hasFired = true;
    impl.resumedAt = *at;
    if (at->empty())
      for (const std::string &id : start)
        fire(id, "started");
  }
  bool isOver = false;
  for (const PhSceneFlowEvent &event : events)
    switch (event.kind) {
    case PhSceneFlowEventKind::Entered:
      fire(event.stateId, "entered");
      break;
    case PhSceneFlowEventKind::Left:
      fire(event.stateId, "left");
      break;
    case PhSceneFlowEventKind::Finished:
      isOver = isOver || event.stateId == info.stateId;
      fire(event.stateId, "done");
      break;
    case PhSceneFlowEventKind::Failed:
      // What was on when the show went down is there no more.
      if (event.stateId == impl.resumedAt && info.stateId.empty()) {
        impl.resumedAt.clear();
        for (const std::string &id : start)
          fire(id, "started");
      } else if (impl.handlesFailure.contains(event.stateId))
        fire(event.stateId, "failed");
      // The refuge itself: to have it on again would fail again, for ever.
      else if (!impl.refuge.contains(event.stateId))
        for (const std::string &id : start)
          fire(id, "failed");
      break;
    case PhSceneFlowEventKind::Unready: // the show goes on as it is
      break;
    }

  PhGraphScene::onSceneUpdate(deltaTime);

  // The ways on. One that is taken by itself is so once in a stay, and not
  // while another state is being made ready already.
  // Nor while it goes by another machine's, which takes them: they are still to
  // be taken here once that one is gone.
  // One that only waits to be taken stops none of them.
  const bool isSettled = !info.stateId.empty() &&
                         (info.nextId.empty() || info.isHeld) &&
                         !all.isFollowing(id());
  std::vector<std::string> go;
  std::map<std::string, std::string> by; // state, and the way to it
  each(std::type_identity<PhSceneTransitionNode>{},
       [&](PhSceneTransitionNode &way) {
         const bool isAsked = way.takeAsked();
         const auto known = impl.ways.find(way.id());
         if (known == impl.ways.end() ||
             !(known->second.isFromAny ||
               std::ranges::find(known->second.from, info.stateId) !=
                   known->second.from.end()))
           return;
         const bool isDue =
             isSettled &&
             ((way.when() == PhSceneTransitionWhen::Finished && isOver) ||
              (way.when() == PhSceneTransitionWhen::After &&
               info.seconds + kSameMoment >= way.seconds()));
         uint64_t &taken = impl.taken[way.id()];
         if (!isAsked && (!isDue || taken == info.entered))
           return;
         taken = info.entered;
         go.push_back(way.id());
       });
  for (const std::string &id : go) {
    std::unordered_set<std::string> before;
    each(std::type_identity<PhSceneStateNode>{}, [&](PhSceneStateNode &state) {
      if (state.isAsked())
        before.insert(state.id());
    });
    fire(id, "to");
    each(std::type_identity<PhSceneStateNode>{}, [&](PhSceneStateNode &state) {
      if (state.isAsked() && !before.contains(state.id()))
        by[state.id()] = id;
    });
  }

  // Of several that are asked for at once, the first in the graph.
  std::string wanted;
  each(std::type_identity<PhSceneStateNode>{}, [&](PhSceneStateNode &state) {
    if (state.takeAsked() && wanted.empty())
      wanted = state.id();
  });
  std::string ready;
  each(std::type_identity<PhSceneStateNode>{}, [&](PhSceneStateNode &state) {
    if (state.takePrepareAsked() && ready.empty())
      ready = state.id();
  });
  // One that was made a moment ago is in no plan yet.
  for (const std::string &asked : {wanted, ready})
    if (!asked.empty() &&
        std::ranges::find(impl.plan.states, asked, &PhSceneFlowState::id) ==
            impl.plan.states.end())
      readAgain();
  if (!ready.empty() && wanted.empty()) {
    impl.failures.erase(ready);
    all.prepare(ready, id());
  }
  each(std::type_identity<PhSceneTakeNode>{}, [&](PhSceneTakeNode &node) {
    const bool isTaken = node.takeAsked();
    if (node.takeLetGoAsked())
      all.letGo(id());
    else if (isTaken && wanted.empty())
      all.take(id());
  });
  if (wanted.empty())
    return;
  impl.failures.erase(wanted);
  const auto way = by.find(wanted);
  all.enter(id(), wanted, way != by.end() ? way->second : std::string());
}

PH_REGISTRATION {
  PhType<PhSceneFlow>("SceneFlow")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphScene>()
      .typeMeta(PhMeta::Description,
                "Which scenes of the project play when, and what leads from "
                "one to the next: states, and ways between them. Choose it at "
                "launch and it plays the show.")
      .typeMeta(PhMeta::SceneKind, "Flow")
      .typeMeta(PhMeta::AssetIcon, "sitemap")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .readOnlyProperty("status", &PhSceneFlow::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What is wrong with it, or how it is doing while it plays.")
      .readOnlyProperty("currentState", &PhSceneFlow::currentState)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The state that is on; empty for none.")
      .method("goTo", &PhSceneFlow::goTo)
      .params({"state"})
      .meta(PhMeta::Description,
            "Have the state of this name on next. False when there is none, or "
            "the flow does not play.");
}
