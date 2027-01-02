#include "scene/PhSceneDirector.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <exception>
#include <format>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <unordered_set>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// How long reading what a state draws on may take before it is given up. The
// state that is on is still on meanwhile, so there is no hurry.
constexpr auto kReadWait = 120s;
// How long a picture or a sound still on its way holds up a state that is
// otherwise ready.
constexpr auto kLoadWait = 5s;
// How long a scene may take to its first step.
constexpr auto kStartWait = 30s;
// A scene that is on and has not made a step for so long no longer answers.
constexpr int64_t kStuckNs = 10'000'000'000;
// Nor is one waited for that has not for so long: to stop it is to wait for it.
constexpr int64_t kSlowNs = 2'000'000'000;
// Updates between the outputs going over and the last scenes being stopped.
constexpr uint64_t kLeaveAfter = 2;
// Of how many of the states that may come next what they draw on is read ahead:
// all of it stays in memory.
constexpr size_t kReadAhead = 3;
constexpr size_t kKeptEvents = 64;

std::string labelOf(const std::string &file) {
  std::string label = PhFilePath::shorten(file);
  if (const size_t root = label.find("://"); root != std::string::npos)
    label.erase(0, root + 3);
  if (label.ends_with(".asset"))
    label.resize(label.size() - 6);
  return label;
}

// A scene a flow has, by what it did with it.
struct Used {
  std::string sceneId;
  bool isOpened = false;  // it was not open before
  bool isStarted = false; // nor did it play
  bool hasPlayed = false;
  // Its state is over, and what is to become of it at that update.
  bool isLeaving = false;
  PhSceneLeave leave = PhSceneLeave::Stop;
  uint64_t leaveAt = 0;
};

// The way to the next state.
struct Change {
  std::string stateId;
  PhSceneFlowPhase phase = PhSceneFlowPhase::Reading;
  std::shared_future<void> read;
  Clock::time_point deadline;
  std::vector<std::string> scenes; // assets, the state's own first
  size_t opened = 0;
  // The steps the scenes had made as they were started.
  std::map<std::string, uint64_t> steps;
};

struct Flow {
  std::string id;
  std::string name;
  uint64_t session = 0;
  PhSceneFlowPlan plan;
  std::string wanted;
  std::optional<Change> change;
  std::string current;
  int64_t enteredNs = 0;
  uint64_t entered = 0;
  std::string problem;
  std::set<std::string> onAir; // assets
  std::map<std::string, Used> used;
  bool isOver = false;
  bool isStuck = false;

  const PhSceneFlowState *state(const std::string &stateId) const {
    const auto it =
        std::ranges::find(plan.states, stateId, &PhSceneFlowState::id);
    return it != plan.states.end() ? &*it : nullptr;
  }
  std::string nameOf(const std::string &stateId) const {
    const PhSceneFlowState *named = state(stateId);
    return named ? named->name : std::string();
  }
  std::string holder() const { return "flow " + id; }
};

// What others read of a flow.
struct Board {
  uint64_t session = 0;
  PhSceneFlowInfo info;
  int64_t enteredNs = 0;
  PhSceneFlowPlan plan;
  std::deque<PhSceneFlowEvent> events;
};

} // namespace

struct PhSceneDirector::Impl {
  // The engine thread's own.
  std::map<std::string, Flow> flows;
  uint64_t updates = 0;
  bool isBusy = false;

  // Nothing is called while it is held.
  mutable std::mutex mutex;
  std::map<std::string, Board> boards;
  std::vector<std::function<void(Impl &)>> orders;
  std::unordered_set<std::string> offAir; // scene ids
  std::map<std::string, PhSceneAssetInfo> assets;
  uint64_t lastSession = 0;
  uint64_t lastEvent = 0;
  uint64_t airRevision = 0;
  PhSignal<PhSceneAirEvent> airChanged;

  // Something the sets above are worked out from changed.
  std::atomic<bool> assetsStale{true};
  std::atomic<bool> airStale{true};
  uint64_t assetsChanged = 0;
  uint64_t projectOpened = 0;
  uint64_t sceneOpened = 0;

  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }

  void order(std::function<void(Impl &)> work) {
    {
      std::lock_guard lock(mutex);
      orders.push_back(std::move(work));
    }
    PhEngine::instance().wake();
  }

  std::optional<PhSceneAssetInfo> asset(const std::string &id) const {
    std::lock_guard lock(mutex);
    const auto it = assets.find(id);
    return it != assets.end() ? std::optional(it->second) : std::nullopt;
  }

  void tell(const Flow &flow, PhSceneFlowEventKind kind,
            const std::string &stateId, std::string message = {}) {
    std::lock_guard lock(mutex);
    const auto it = boards.find(flow.id);
    if (it == boards.end() || it->second.session != flow.session)
      return;
    auto &events = it->second.events;
    events.push_back({++lastEvent, kind, stateId, std::move(message)});
    while (events.size() > kKeptEvents)
      events.pop_front();
  }

  void publish(const Flow &flow) {
    std::lock_guard lock(mutex);
    const auto it = boards.find(flow.id);
    if (it == boards.end() || it->second.session != flow.session)
      return;
    PhSceneFlowInfo &info = it->second.info;
    info.stateId = flow.current;
    if (const PhSceneFlowState *state = flow.state(flow.current))
      info.state = state->name;
    else if (flow.current.empty())
      info.state.clear();
    info.nextId = flow.change ? flow.change->stateId : std::string();
    info.next = flow.nameOf(info.nextId);
    info.phase = flow.change ? flow.change->phase : PhSceneFlowPhase::Settled;
    info.problem = flow.problem;
    info.entered = flow.entered;
    it->second.enteredNs = flow.enteredNs;
  }

  void findAssets();
  void findOffAir();

  // ── One flow ──────────────────────────────────────────────────────────────
  void step(Flow &flow);
  void consider(Flow &flow);
  void advance(Flow &flow);
  bool open(Flow &flow, const std::string &asset);
  void startScenes(Flow &flow);
  void takeOver(Flow &flow);
  void abandon(Flow &flow);
  void fail(Flow &flow, std::string why);
  void leaveNext(Flow &flow);
  void leave(Flow &flow, const std::string &asset);
  void watch(Flow &flow);
  void readAhead(const Flow &flow);
  void finish(Flow &flow);

  bool isOnElsewhere(const Flow &flow, const std::string &asset) const {
    return std::ranges::any_of(flows, [&](const auto &other) {
      return other.first != flow.id && other.second.onAir.contains(asset);
    });
  }
  static bool isRunning(const std::string &sceneId) {
    return scenes().findSceneStateForId(sceneId) ==
           PhScene::SceneState::Running;
  }
  // Plays, and has not made a step for `ns`. One without a thread of its own is
  // stepped from here, and a show driven frame by frame is as slow as it is.
  static bool isSilent(const std::string &sceneId, int64_t ns) {
    const auto runtime = scenes().findRuntimeForSceneId(sceneId);
    if (!runtime || !runtime->isThreaded() || PhShowClock::isDriven() ||
        runtime->lifecycleSnapshot().sceneState != PhScene::SceneState::Running)
      return false;
    const int64_t last = PhSceneBoard::lastStepTimeNs(sceneId);
    return last != 0 && PhHostClock::now() - last > ns;
  }
};

void PhSceneDirector::Impl::findAssets() {
  if (!assetsStale.exchange(false))
    return;
  std::map<std::string, PhSceneAssetInfo> found;
  const auto &server = PhEngine::instance().getSubsystem<PhAssetServer>();
  const PhTypeInfo *flow = PhTypeRegistry::findType("SceneFlow");
  for (const std::string &path : server.assetPathsOfType("Scene")) {
    const PhAsset *asset = server.findByPath(path);
    if (!asset || !server.isOffered(path))
      continue;
    const PhTypeInfo *type = PhTypeRegistry::findType(asset->typeName);
    found[asset->id] = {asset->id, path, labelOf(path),
                        type && flow && type->isDerivedFrom(flow)};
  }
  std::vector<std::string> flowPaths;
  for (const auto &[_, asset] : found)
    if (asset.isFlow)
      flowPaths.push_back(asset.path);
  {
    std::lock_guard lock(mutex);
    assets = std::move(found);
  }
  // What an open flow says is wrong with it was worked out with the last ones.
  // One that plays looks again by itself.
  for (const std::string &path : flowPaths)
    if (const auto runtime =
            scenes().findRuntimeForSceneId(scenes().getSceneId(path)))
      runtime->postTask([](PhScene &scene) {
        if (scene.sceneState() == PhScene::SceneState::Stopped)
          scene.previewExpressions();
      });
}

void PhSceneDirector::Impl::findOffAir() {
  if (!airStale.exchange(false))
    return;
  std::set<std::string> theirs;
  std::set<std::string> on;
  for (const auto &[_, flow] : flows) {
    theirs.insert(flow.plan.alwaysOn.begin(), flow.plan.alwaysOn.end());
    for (const PhSceneFlowState &state : flow.plan.states)
      theirs.insert(state.scenes.begin(), state.scenes.end());
    for (const auto &[asset, used] : flow.used)
      theirs.insert(asset);
    on.insert(flow.onAir.begin(), flow.onAir.end());
  }
  std::unordered_set<std::string> off;
  for (const std::string &id : theirs)
    if (!on.contains(id))
      if (const auto found = asset(id))
        if (std::string sceneId = scenes().getSceneId(found->path);
            !sceneId.empty())
          off.insert(std::move(sceneId));
  {
    std::lock_guard lock(mutex);
    if (offAir == off)
      return;
    offAir = std::move(off);
  }
  airChanged.notify({++airRevision});
}

void PhSceneDirector::Impl::step(Flow &flow) {
  if (!flow.wanted.empty())
    consider(flow);
  if (flow.change)
    advance(flow);
  leaveNext(flow);
  watch(flow);
  publish(flow);
}

// Begins the way to the state that was asked for.
void PhSceneDirector::Impl::consider(Flow &flow) {
  const std::string stateId = std::exchange(flow.wanted, {});
  const PhSceneFlowState *state = flow.state(stateId);
  if (!state || (flow.change && flow.change->stateId == stateId))
    return;
  if (flow.change)
    abandon(flow);
  flow.problem.clear();
  if (flow.current == stateId)
    return;

  Change change;
  change.stateId = stateId;
  for (const std::string &id : state->scenes)
    if (std::ranges::find(change.scenes, id) == change.scenes.end())
      change.scenes.push_back(id);
  const size_t own = change.scenes.size();
  for (const std::string &id : flow.plan.alwaysOn)
    if (std::ranges::find(change.scenes, id) == change.scenes.end())
      change.scenes.push_back(id);
  flow.change = std::move(change);

  std::vector<std::string> unread;
  for (size_t i = flow.change->scenes.size(); i-- > 0;) {
    const std::string id = flow.change->scenes[i];
    const auto found = asset(id);
    if (!found || found->isFlow) {
      const std::string why = found ? "'" + found->label +
                                          "' is a Scene Flow, which is no "
                                          "scene of a state"
                                    : "a scene of it is not in the project";
      if (i < own) {
        fail(flow, why);
        return;
      }
      // What plays with every state holds none of them up.
      PH_LOG_WARN("Scene Flow '{}': always on: {}", flow.name, why);
      std::erase(flow.change->scenes, id);
      continue;
    }
    // One that is on its way out is stopped now: it begins anew.
    if (const auto it = flow.used.find(id);
        it != flow.used.end() && it->second.isLeaving)
      leave(flow, id);
    if (scenes().getSceneId(found->path).empty())
      unread.push_back(found->path);
  }
  flow.change->deadline = Clock::now() + kReadWait;
  if (unread.empty())
    flow.change->phase = PhSceneFlowPhase::Opening;
  else
    flow.change->read =
        scenes().preloadScenes(unread, [] { PhEngine::instance().wake(); });
}

void PhSceneDirector::Impl::advance(Flow &flow) {
  Change &change = *flow.change;
  const auto now = Clock::now();
  switch (change.phase) {
  case PhSceneFlowPhase::Settled:
    return;
  case PhSceneFlowPhase::Reading:
    if (change.read.wait_for(0s) != std::future_status::ready) {
      if (now > change.deadline)
        fail(flow, "reading what it uses takes too long");
      return;
    }
    change.phase = PhSceneFlowPhase::Opening;
    return;
  case PhSceneFlowPhase::Opening:
    // ⚠️ One in an update: to open a scene holds this thread, and it is the one
    // that hands the outputs of the state that is on their frames.
    if (change.opened < change.scenes.size()) {
      const std::string id = change.scenes[change.opened++];
      if (!open(flow, id))
        return;
    }
    if (change.opened == change.scenes.size()) {
      change.phase = PhSceneFlowPhase::Loading;
      change.deadline = now + kLoadWait;
    }
    return;
  case PhSceneFlowPhase::Loading:
    if (!PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
            0ms) &&
        now < change.deadline)
      return;
    startScenes(flow);
    change.phase = PhSceneFlowPhase::Starting;
    change.deadline = now + kStartWait;
    return;
  case PhSceneFlowPhase::Starting:
    for (const auto &[sceneId, seen] : change.steps)
      if (PhSceneBoard::stepCount(sceneId) <= seen) {
        if (!scenes().hasSceneId(sceneId))
          fail(flow, "a scene of it was closed");
        else if (now > change.deadline)
          fail(flow, "a scene of it does not play");
        return;
      }
    takeOver(flow);
    return;
  }
}

// False when the state was given up for it.
bool PhSceneDirector::Impl::open(Flow &flow, const std::string &id) {
  const auto found = asset(id);
  if (!found) {
    fail(flow, "a scene of it is no longer in the project");
    return false;
  }
  auto &server = scenes();
  std::string sceneId = server.getSceneId(found->path);
  // A composite keeps what playing changed, so it begins anew only from its
  // file.
  if (const auto it = flow.used.find(id);
      it != flow.used.end() && it->second.hasPlayed && it->second.isOpened &&
      !flow.onAir.contains(id) && !isOnElsewhere(flow, id) &&
      server.findSceneTypeForId(sceneId) ==
          PhScene::SceneType::SceneComposite &&
      server.findSceneStateForId(sceneId) == PhScene::SceneState::Stopped &&
      server.releaseScene(sceneId, flow.holder(), true)) {
    flow.used.erase(it);
    sceneId.clear();
  }

  const bool wasOpen = !sceneId.empty();
  if (!wasOpen) {
    try {
      sceneId = server.openSceneToPlay(found->path);
    } catch (const std::exception &e) {
      PH_LOG_ERROR("Scene Flow '{}': opening '{}': {}", flow.name, found->label,
                   e.what());
    }
    if (sceneId.empty()) {
      fail(flow, "'" + found->label + "' did not open");
      return false;
    }
    if (server.threadsScenes())
      if (const auto runtime = server.findRuntimeForSceneId(sceneId))
        runtime->setThreaded(true);
  }
  server.holdScene(sceneId, flow.holder());
  Used &used = flow.used[id];
  // Closed by someone else and opened again, it is another.
  if (used.sceneId != sceneId)
    used = {.sceneId = sceneId, .isOpened = !wasOpen};
  airStale = true;
  return true;
}

void PhSceneDirector::Impl::startScenes(Flow &flow) {
  auto &server = scenes();
  for (const std::string &id : flow.change->scenes) {
    Used &used = flow.used[id];
    const auto state = server.findSceneStateForId(used.sceneId);
    // One that plays already, for the state that is on or for someone else,
    // just goes on.
    if (state && *state != PhScene::SceneState::Running) {
      if (*state == PhScene::SceneState::Paused)
        server.resumeScene(used.sceneId);
      else
        server.startScene(used.sceneId);
      used.isStarted = true;
      used.hasPlayed = true;
    }
    flow.change->steps[used.sceneId] = PhSceneBoard::stepCount(used.sceneId);
  }
}

void PhSceneDirector::Impl::takeOver(Flow &flow) {
  const Change change = std::move(*flow.change);
  flow.change.reset();
  const std::string before = std::exchange(flow.current, change.stateId);
  const PhSceneFlowState *left = flow.state(before);
  flow.onAir = {change.scenes.begin(), change.scenes.end()};
  for (auto &[id, used] : flow.used)
    if (!flow.onAir.contains(id) && !used.isLeaving) {
      used.isLeaving = true;
      used.leave = left ? left->onLeave : PhSceneLeave::Stop;
      used.leaveAt = updates + kLeaveAfter;
    }
  flow.enteredNs = PhHostClock::now();
  ++flow.entered;
  flow.isOver = false;
  flow.isStuck = false;
  flow.problem.clear();
  airStale = true;
  PH_LOG_INFO("Scene Flow '{}': {}", flow.name, flow.nameOf(flow.current));
  if (!before.empty())
    tell(flow, PhSceneFlowEventKind::Left, before);
  tell(flow, PhSceneFlowEventKind::Entered, flow.current);
  readAhead(flow);
}

// What was opened for a state that does not come after all goes again.
void PhSceneDirector::Impl::abandon(Flow &flow) {
  if (!flow.change)
    return;
  for (const std::string &id : flow.change->scenes)
    if (const auto it = flow.used.find(id);
        it != flow.used.end() && !flow.onAir.contains(id)) {
      it->second.isLeaving = true;
      it->second.leave =
          it->second.isOpened ? PhSceneLeave::Close : PhSceneLeave::Stop;
      it->second.leaveAt = updates;
    }
  flow.change.reset();
  airStale = true;
}

void PhSceneDirector::Impl::fail(Flow &flow, std::string why) {
  const std::string stateId = flow.change->stateId;
  abandon(flow);
  flow.problem = "'" + flow.nameOf(stateId) + "' did not come: " + why;
  PH_LOG_WARN("Scene Flow '{}': {}", flow.name, flow.problem);
  tell(flow, PhSceneFlowEventKind::Failed, stateId, std::move(why));
}

// One in an update, as with opening them.
void PhSceneDirector::Impl::leaveNext(Flow &flow) {
  for (const auto &[id, used] : flow.used)
    if (used.isLeaving && updates >= used.leaveAt &&
        !isSilent(used.sceneId, kSlowNs)) {
      leave(flow, std::string(id));
      return;
    }
}

void PhSceneDirector::Impl::leave(Flow &flow, const std::string &id) {
  const auto it = flow.used.find(id);
  if (it == flow.used.end())
    return;
  auto &server = scenes();
  Used &used = it->second;
  used.isLeaving = false;
  const bool isOn = isOnElsewhere(flow, id);
  if (used.leave == PhSceneLeave::Pause && !isOn) {
    if (isRunning(used.sceneId))
      server.pauseScene(used.sceneId);
    return;
  }
  if (!isOn)
    server.stopScene(used.sceneId);
  if (used.leave != PhSceneLeave::Close)
    return;
  server.releaseScene(used.sceneId, flow.holder(), used.isOpened);
  flow.used.erase(it);
  airStale = true;
}

void PhSceneDirector::Impl::watch(Flow &flow) {
  const PhSceneFlowState *state = flow.state(flow.current);
  if (!state)
    return;
  if (!flow.isOver && !state->scenes.empty())
    if (const auto it = flow.used.find(state->scenes.front());
        it != flow.used.end() && PhSceneBoard::isOver(it->second.sceneId)) {
      flow.isOver = true;
      tell(flow, PhSceneFlowEventKind::Finished, flow.current);
    }
  if (flow.isStuck)
    return;
  for (const std::string &id : flow.onAir)
    if (const auto it = flow.used.find(id);
        it != flow.used.end() && isSilent(it->second.sceneId, kStuckNs)) {
      flow.isStuck = true;
      const auto found = asset(id);
      const std::string why =
          "'" + (found ? found->label : id) + "' no longer answers";
      flow.problem = why;
      PH_LOG_ERROR("Scene Flow '{}': {}", flow.name, why);
      tell(flow, PhSceneFlowEventKind::Failed, flow.current, why);
      return;
    }
}

void PhSceneDirector::Impl::readAhead(const Flow &flow) {
  const PhSceneFlowState *state = flow.state(flow.current);
  if (!state)
    return;
  std::vector<std::string> paths;
  for (const std::string &next :
       std::vector(state->next.begin(),
                   state->next.begin() + static_cast<std::ptrdiff_t>(std::min(
                                             state->next.size(), kReadAhead))))
    if (const PhSceneFlowState *coming = flow.state(next))
      for (const std::string &id : coming->scenes)
        if (const auto found = asset(id);
            found && !found->isFlow &&
            scenes().getSceneId(found->path).empty() &&
            std::ranges::find(paths, found->path) == paths.end())
          paths.push_back(found->path);
  if (!paths.empty())
    scenes().preloadScenes(paths);
}

// The flow no longer plays.
void PhSceneDirector::Impl::finish(Flow &flow) {
  auto &server = scenes();
  flow.onAir.clear();
  for (const auto &[id, used] : flow.used) {
    // ⚠️ One that no longer answers would hold this thread for good.
    if (isSilent(used.sceneId, kSlowNs))
      continue;
    if (used.isStarted && !isOnElsewhere(flow, id))
      server.stopScene(used.sceneId);
    server.releaseScene(used.sceneId, flow.holder(), used.isOpened);
  }
}

// ── The subsystem ───────────────────────────────────────────────────────────

PhSceneDirector::PhSceneDirector() : _impl(std::make_unique<Impl>()) {}
PhSceneDirector::~PhSceneDirector() { finalize(); }

bool PhSceneDirector::initialize() {
  auto &engine = PhEngine::instance();
  if (auto *assets = engine.findSubsystem<PhAssetServer>();
      assets && !_impl->assetsChanged)
    _impl->assetsChanged =
        assets->changed().connect([impl = _impl.get()](const auto &) {
          impl->assetsStale = true;
          impl->airStale = true;
        });
  if (!_impl->projectOpened)
    _impl->projectOpened = engine.projectOpened().connect(
        [impl = _impl.get()](const auto &) { impl->assetsStale = true; });
  // One the editor opens while a flow plays may be one of its.
  if (auto *scenes = engine.findSubsystem<PhSceneServer>();
      scenes && !_impl->sceneOpened)
    _impl->sceneOpened = scenes->opened().connect(
        [impl = _impl.get()](const auto &) { impl->airStale = true; });
  return true;
}

void PhSceneDirector::finalize() {
  clear();
  auto &engine = PhEngine::instance();
  if (auto *assets = engine.findSubsystem<PhAssetServer>();
      assets && _impl->assetsChanged)
    assets->changed().disconnect(_impl->assetsChanged);
  if (auto *scenes = engine.findSubsystem<PhSceneServer>();
      scenes && _impl->sceneOpened)
    scenes->opened().disconnect(_impl->sceneOpened);
  if (_impl->projectOpened)
    engine.projectOpened().disconnect(_impl->projectOpened);
  _impl->assetsChanged = _impl->sceneOpened = _impl->projectOpened = 0;
}

void PhSceneDirector::clear() {
  _impl->flows.clear();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->orders.clear();
    _impl->boards.clear();
    _impl->offAir.clear();
    _impl->assets.clear();
  }
  _impl->assetsStale = true;
  _impl->airStale = true;
}

uint64_t PhSceneDirector::begin(const std::string &flowId,
                                const std::string &name, PhSceneFlowPlan plan) {
  uint64_t session = 0;
  uint64_t after = 0;
  {
    std::lock_guard lock(_impl->mutex);
    session = ++_impl->lastSession;
    after = _impl->lastEvent;
    Board board;
    board.session = session;
    board.info.flowId = flowId;
    board.info.name = name;
    board.plan = plan;
    _impl->boards[flowId] = std::move(board);
  }
  _impl->order([flowId, name, plan = std::move(plan), session](Impl &impl) {
    Flow &flow = impl.flows[flowId];
    flow = {};
    flow.id = flowId;
    flow.name = name;
    flow.session = session;
    flow.plan = plan;
    impl.airStale = true;
  });
  return after;
}

void PhSceneDirector::setPlan(const std::string &flowId, PhSceneFlowPlan plan) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto it = _impl->boards.find(flowId);
    if (it == _impl->boards.end())
      return;
    it->second.plan = plan;
  }
  _impl->order([flowId, plan = std::move(plan)](Impl &impl) {
    const auto it = impl.flows.find(flowId);
    if (it == impl.flows.end())
      return;
    it->second.plan = plan;
    impl.airStale = true;
  });
}

void PhSceneDirector::end(const std::string &flowId) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->boards.erase(flowId) == 0)
      return;
  }
  _impl->order([flowId](Impl &impl) {
    const auto it = impl.flows.find(flowId);
    if (it == impl.flows.end())
      return;
    Flow flow = std::move(it->second);
    impl.flows.erase(it);
    impl.finish(flow);
    impl.airStale = true;
  });
}

void PhSceneDirector::enter(const std::string &flowId,
                            const std::string &stateId) {
  if (stateId.empty())
    return;
  _impl->order([flowId, stateId](Impl &impl) {
    if (const auto it = impl.flows.find(flowId); it != impl.flows.end())
      it->second.wanted = stateId;
  });
}

std::vector<PhSceneFlowInfo> PhSceneDirector::flows() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhSceneFlowInfo> infos;
  for (const auto &[_, board] : _impl->boards) {
    infos.push_back(board.info);
    if (board.enteredNs != 0)
      infos.back().seconds =
          static_cast<double>(PhHostClock::now() - board.enteredNs) * 1e-9;
  }
  return infos;
}

std::optional<PhSceneFlowInfo>
PhSceneDirector::find(const std::string &flowId) const {
  for (PhSceneFlowInfo &info : flows())
    if (info.flowId == flowId)
      return std::move(info);
  return std::nullopt;
}

std::vector<PhSceneFlowEvent>
PhSceneDirector::eventsSince(const std::string &flowId,
                             uint64_t sequence) const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhSceneFlowEvent> events;
  if (const auto it = _impl->boards.find(flowId); it != _impl->boards.end())
    for (const PhSceneFlowEvent &event : it->second.events)
      if (event.sequence > sequence)
        events.push_back(event);
  return events;
}

bool PhSceneDirector::goTo(const std::string &state,
                           const std::string &flowId) {
  std::string inFlow;
  std::string stateId;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[id, board] : _impl->boards) {
      if (flowId.empty() ? _impl->boards.size() != 1 : id != flowId)
        continue;
      for (const PhSceneFlowState &each : board.plan.states)
        if (stateId.empty() && (each.id == state || each.name == state)) {
          inFlow = id;
          stateId = each.id;
        }
    }
  }
  if (stateId.empty())
    return false;
  enter(inFlow, stateId);
  return true;
}

bool PhSceneDirector::isOffAir(const std::string &sceneId) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->offAir.contains(sceneId);
}

PhSignal<PhSceneAirEvent> &PhSceneDirector::airChanged() {
  return _impl->airChanged;
}

std::optional<PhSceneAssetInfo>
PhSceneDirector::findSceneAsset(const std::string &id) const {
  return _impl->asset(id);
}

std::string PhSceneDirector::sceneOptions() const {
  std::vector<std::pair<std::string, std::string>> byLabel;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[id, asset] : _impl->assets)
      if (!asset.isFlow)
        byLabel.emplace_back(asset.label, id);
  }
  std::ranges::sort(byLabel);
  std::string options;
  for (const auto &[label, id] : byLabel)
    options += (options.empty() ? "" : "\n") + id + "\t" + label;
  return options;
}

void PhSceneDirector::update() {
  Impl &impl = *_impl;
  ++impl.updates;
  impl.findAssets();
  std::vector<std::function<void(Impl &)>> orders;
  {
    std::lock_guard lock(impl.mutex);
    orders.swap(impl.orders);
  }
  for (const auto &order : orders)
    order(impl);
  bool isBusy = false;
  for (auto &[_, flow] : impl.flows) {
    impl.step(flow);
    // Reading is over when it says so, the rest goes on with every update.
    isBusy |=
        (flow.change && flow.change->phase != PhSceneFlowPhase::Reading) ||
        std::ranges::any_of(
            flow.used, [](const auto &each) { return each.second.isLeaving; });
  }
  impl.findOffAir();
  impl.isBusy = isBusy;
}

bool PhSceneDirector::isBusy() const { return _impl->isBusy; }

PH_REGISTRATION {
  PhEnum<PhSceneLeave>("SceneLeave")
      .module("Scene")
      .value("Stop", PhSceneLeave::Stop)
      .value("Pause", PhSceneLeave::Pause)
      .value("Close", PhSceneLeave::Close);
  PhEnum<PhSceneFlowPhase>("SceneFlowPhase")
      .module("Scene")
      .value("Settled", PhSceneFlowPhase::Settled)
      .value("Reading", PhSceneFlowPhase::Reading)
      .value("Opening", PhSceneFlowPhase::Opening)
      .value("Loading", PhSceneFlowPhase::Loading)
      .value("Starting", PhSceneFlowPhase::Starting);

  PhType<PhSceneFlowInfo>("SceneFlowInfo")
      .module("Scene")
      .constructor<>()
      .property("flowId", &PhSceneFlowInfo::flowId)
      .meta(PhMeta::Description, "The id of the Scene Flow's scene.")
      .property("name", &PhSceneFlowInfo::name)
      .property("stateId", &PhSceneFlowInfo::stateId)
      .property("state", &PhSceneFlowInfo::state)
      .meta(PhMeta::Description,
            "The name of the state that is on; empty before the first.")
      .property("nextId", &PhSceneFlowInfo::nextId)
      .property("next", &PhSceneFlowInfo::next)
      .meta(PhMeta::Description,
            "The name of the state being made ready; empty for none.")
      .property("phase", &PhSceneFlowInfo::phase)
      .meta(PhMeta::Description, "How far that is.")
      .property("seconds", &PhSceneFlowInfo::seconds)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long the state has been on.")
      .property("problem", &PhSceneFlowInfo::problem)
      .meta(PhMeta::Description,
            "Why the last state that was asked for did not come.")
      .property("entered", &PhSceneFlowInfo::entered)
      .meta(PhMeta::Description, "How many states it has entered.");

  PhType<PhSceneDirector>("SceneDirector")
      .module("Scene")
      .base<PhSubsystem>()
      .method("flows", &PhSceneDirector::flows)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The Scene Flows that play: which state each is in, which is being "
            "made ready and how far that is.")
      .method("goTo", &PhSceneDirector::goTo)
      .params({"state", "flowId"})
      .meta(PhMeta::Description,
            "Have a state of a Scene Flow on next, by its name or id. flowId "
            "may be empty when one flow plays. The state that is on stays on "
            "until that one is ready; flows() tells when. False when there is "
            "no such state.")
      .method("isOffAir", &PhSceneDirector::isOffAir)
      .params({"sceneId"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Whether a scene waits for its turn in a Scene Flow, and so "
            "reaches no output now.");
}
