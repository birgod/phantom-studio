#include "scene/PhSceneDirector.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneFlowJournal.hpp"
#include "scene/PhScenePlayer.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneWiring.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <iterator>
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
// How long who shows the flow may take to have the picture of the next state.
constexpr auto kSeeWait = 3s;
// How long a scene may take to its first step.
constexpr auto kStartWait = 30s;
// A scene that is on and has not made a step for so long no longer answers.
constexpr int64_t kStuckNs = 10'000'000'000;
// Nor is one waited for that has not for so long: to stop it is to wait for it.
constexpr int64_t kSlowNs = 2'000'000'000;
// Updates between the outputs going over and the last scenes being stopped.
constexpr uint64_t kLeaveAfter = 2;
// And the time who shows the flow has to have let go of their picture.
constexpr int64_t kLookAwayNs = 100'000'000;
// How far ahead a fade is told, in seconds: it is taken up with the next step.
constexpr double kFadeLead = 0.03;
// How long before a state takes over the other machines of a show hear of it: a
// packet that is lost has gone out again by then.
constexpr int64_t kTellAheadNs = 100'000'000;
// Of how many of the states that may come next what they draw on is read ahead:
// all of it stays in memory.
constexpr size_t kReadAhead = 3;
// For how many steps a flow that begins has to ask for no state to be one that
// waits for something to have it on.
constexpr uint64_t kIdleSteps = 4;
// How often a flow begins again with a state that does not last, and how long
// one is on that did.
constexpr int kMostResumed = 2;
constexpr int64_t kLastedNs = 60'000'000'000;
constexpr size_t kKeptEvents = 64;
// How often the file of a scene that is not open is looked at again.
constexpr auto kLookAtFile = 2s;
// And at what the scenes of a flow that does not play can be wired with.
constexpr auto kLookAtPins = 500ms;

// The pictures of an open scene.
std::vector<PhScenePin> picturesOf(const std::string &sceneId) {
  std::vector<PhScenePin> pins = phPinsOfScene(sceneId);
  std::erase_if(pins, [](const PhScenePin &pin) {
    return pin.kind == PhScenePinKind::Input;
  });
  return pins;
}

PhScenePicture pictureAt(const std::string &sceneId, const PhScenePin &pin) {
  const bool isCanvas = pin.kind == PhScenePinKind::Canvas;
  return {.sceneId = sceneId,
          .canvasId = isCanvas ? pin.objectId : std::string(),
          .cameraId = isCanvas ? std::string() : pin.objectId,
          .label = pin.label};
}

// What the files of scenes have, as read on loading threads.
struct PinFiles {
  struct Entry {
    std::string file;
    std::filesystem::file_time_type written;
    Clock::time_point looked;
    bool isReading = false;
    PhScenePins pins;
  };
  std::mutex mutex;
  std::map<std::string, Entry> entries; // by asset
};

// How a scene is heard from now on; none: as it is.
void fade(const std::string &sceneId,
          const std::optional<PhAudioStem::Fade> &how) {
  if (const auto player = PhSceneBoard::playerOf(sceneId))
    player->setFade(how);
}

double mixNow() {
  const auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  return audio ? audio->mixTime() : 0.0;
}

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
  int64_t leaveNs = 0; // nor before this, on PhShowClock
};

// The way to the next state.
struct Change {
  std::string stateId;
  std::string wayId;
  uint64_t turn = 0;
  int64_t takenNs = 0; // when it is to take over, once that is known
  PhSceneChange how;
  PhScenePicture picture;
  bool isHeld = false;     // made ready, and no more until it is taken
  bool isAskedFor = false; // whoever shows the flow was told of the picture
  PhSceneFlowPhase phase = PhSceneFlowPhase::Reading;
  std::shared_future<void> read;
  Clock::time_point deadline;
  std::vector<std::string> scenes; // assets, the state's own first
  size_t opened = 0;
  // The steps the scenes had made as they were started.
  std::map<std::string, uint64_t> steps;
  std::set<std::string> started; // of them, those that did not play; scene ids
  // The steps of the flows among them as each was first seen to ask for
  // nothing.
  std::map<std::string, uint64_t> idle;
};

struct Flow {
  std::string id;
  std::string name;
  uint64_t session = 0;
  PhSceneFlowPlan plan;
  std::string asset; // its id, if it is one
  std::string wanted;
  std::string wantedBy;     // the way, if it is known
  bool isOnlyReady = false; // it is wanted made ready, not on
  std::optional<Change> change;
  std::string current;
  std::string by;    // the way to it
  uint64_t turn = 0; // it was asked for with
  // The last turn of the one it goes by that was taken up here. Once: a state
  // that does not come here is not tried for ever.
  uint64_t followed = 0;
  std::string heldThere; // and the state that one was last seen to have ready
  std::string former; // the state before, whose scenes may be on their way out
  // What is shown of it, and of the one before while that is going.
  PhScenePicture picture;
  PhScenePicture before;
  PhSceneChange how;
  int64_t beginNs = 0; // PhShowClock, as are all of these
  int64_t overNs = 0;
  bool isChanging = false;
  int64_t enteredNs = 0;
  uint64_t entered = 0;
  std::string problem;
  std::set<std::string> onAir; // assets
  std::string resumedAt;       // the state it began with again
  int resumed = 0;             // how often in a row, without it lasting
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

// Until when something is waited for. A show that is made frame by frame has
// the time: what does not come is missing in it for good.
Clock::time_point endOf(Clock::duration wait) {
  return Clock::now() +
         (PhShowClock::isDriven()
              ? std::max<Clock::duration>(wait, PhShowClock::patience())
              : wait);
}

// What others read of a flow.
struct Board {
  uint64_t session = 0;
  bool isKnown = false; // the director has been through it
  std::string asset;
  std::string resumedAt;
  int resumed = 0;
  struct Tally {
    uint64_t visits = 0;
    double seconds = 0.0; // but for the one that is on
  };
  std::map<std::string, Tally> tallies; // by state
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
  bool isLeading = false;
  std::set<std::string> begun; // assets of flows: once in a run

  // Nothing is called while it is held.
  mutable std::mutex mutex;
  bool resumes = false;
  PhSceneFlowJournal journal;
  std::map<std::string, Board> boards;
  std::vector<std::function<void(Impl &)>> orders;
  std::unordered_set<std::string> offAir;          // scene ids
  std::unordered_set<std::string> played;          // likewise
  std::map<std::string, PhSceneFlowLead> followed; // by flow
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
  // Who shows a picture of whom, as the board was told.
  std::vector<std::string> edges;
  // Which input has which picture, as they were told.
  std::vector<PhSceneWiring::Wire> wiring;
  // What the flows say that are open and do not play, by their scenes.
  std::map<std::string, PhSceneFlowPlan> previews;
  std::shared_ptr<PinFiles> files = std::make_shared<PinFiles>();
  // What the scenes of each of those had to be wired with.
  std::map<std::string, std::string> previewPins;
  Clock::time_point lookedAtPins;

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
    it->second.isKnown = true;
    it->second.asset = flow.asset;
    it->second.resumedAt = flow.resumedAt;
    it->second.resumed = flow.resumed;
    PhSceneFlowInfo &info = it->second.info;
    const auto outer = around(flow);
    info.within = outer.empty() ? std::string() : outer.front()->id;
    info.stateId = flow.current;
    if (const PhSceneFlowState *state = flow.state(flow.current))
      info.state = state->name;
    else if (flow.current.empty())
      info.state.clear();
    info.nextId = flow.change ? flow.change->stateId : flow.wanted;
    info.next = flow.nameOf(info.nextId);
    info.phase = flow.change       ? flow.change->phase
                 : flow.isChanging ? PhSceneFlowPhase::Changing
                                   : PhSceneFlowPhase::Settled;
    info.isHeld = flow.change ? flow.change->isHeld
                              : flow.isOnlyReady && !flow.wanted.empty();
    info.problem = flow.problem;
    info.entered = flow.entered;
    it->second.enteredNs = flow.enteredNs;
  }

  std::optional<PhSceneFlowLead> leadOf(const std::string &flowId) const {
    std::lock_guard lock(mutex);
    const auto it = followed.find(flowId);
    return it != followed.end() ? std::optional(it->second) : std::nullopt;
  }

  // As PhMeta::OptionsMethod has choices.
  std::string options(bool isFlow, const std::string &but = {}) const;

  void findAssets();
  void findOffAir();
  void findEdges();
  void findWires(std::vector<PhSceneDependency> &found);
  void lookAtPins(const PhSceneDirector &director);
  static void lookAgain(const std::string &flowId);

  // ── One flow ──────────────────────────────────────────────────────────────
  void step(Flow &flow);
  void consider(Flow &flow);
  void advance(Flow &flow);
  bool open(Flow &flow, const std::string &asset);
  void startScenes(Flow &flow);
  PhSceneChange howTo(const Flow &flow, const std::string &stateId,
                      const std::string &wayId) const;
  PhScenePicture pictureOf(const Flow &flow) const;
  void show(const Flow &flow) const;
  void takeOver(Flow &flow);
  void abandon(Flow &flow);
  void fail(Flow &flow, std::string why);
  bool isPreparing(const Entered *since) const;
  static void letGo(Flow &flow, Impl &impl);
  bool reach(const std::string &flowId,
             std::function<void(Impl &, Flow &)> work);
  std::pair<std::string, std::string> named(const std::string &state,
                                            const std::string &flowId) const;
  void leaveNext(Flow &flow);
  void leave(Flow &flow, const std::string &asset);
  void watch(Flow &flow);
  void readAhead(const Flow &flow);
  void finish(Flow &flow);

  // ── What stays ────────────────────────────────────────────────────────────
  std::string lastStateOf(Flow &flow);
  void keep(const Flow &flow);
  void keepEnded(const Board &board);
  void write(const Flow &flow, PhSceneFlowJournal::Line line);
  void writeStopped(const Flow &flow);
  bool doesResume() const {
    std::lock_guard lock(mutex);
    return resumes;
  }

  // ── A flow that is a scene of another ─────────────────────────────────────
  // Those that have started it.
  std::vector<const Flow *> around(const Flow &flow) const {
    std::vector<const Flow *> found;
    for (const auto &[id, other] : flows)
      if (std::ranges::any_of(other.used, [&](const auto &each) {
            return each.second.sceneId == flow.id && each.second.isStarted;
          }))
        found.push_back(&other);
    return found;
  }
  // Whether that is the flow itself, or one around it.
  bool isIn(const Flow &flow, const std::string &asset) const {
    return flow.asset == asset ||
           std::ranges::any_of(around(flow), [&](const Flow *outer) {
             return isIn(*outer, asset);
           });
  }
  // Its scenes are on air only while it is itself.
  bool isOnAir(const Flow &flow) const {
    const auto outer = around(flow);
    return outer.empty() || std::ranges::any_of(outer, [&](const Flow *each) {
             return each->onAir.contains(flow.asset) && isOnAir(*each);
           });
  }
  // The state it begins for is to be faded in.
  bool isHushed(const Flow &flow) const {
    return std::ranges::any_of(around(flow), [&](const Flow *outer) {
      return outer->change && !outer->onAir.contains(flow.asset) &&
             (outer->change->how.soundSeconds() > 0.0 || isHushed(*outer));
    });
  }
  // A scene, or all that plays of a flow.
  void fadeAll(const std::string &sceneId, const PhAudioStem::Fade &how) const {
    const auto it = flows.find(sceneId);
    if (it == flows.end()) {
      fade(sceneId, how);
      return;
    }
    for (const auto &[_, used] : it->second.used)
      if (!used.isLeaving)
        fadeAll(used.sceneId, how);
  }
  // Nothing is to come of it any more.
  bool isOver(const std::string &sceneId) const {
    const auto it = flows.find(sceneId);
    if (it == flows.end())
      return PhSceneBoard::isOver(sceneId);
    const PhSceneFlowState *state = it->second.state(it->second.current);
    return state && it->second.isOver && state->next.empty();
  }
  // It has a state on, or nothing in it asks for one. Of a scene that has made
  // its first step; true for any that is no flow.
  bool hasBegun(Change &change, const std::string &sceneId) const {
    {
      std::lock_guard lock(mutex);
      const auto board = boards.find(sceneId);
      if (board == boards.end())
        return true;
      const auto it = flows.find(sceneId);
      if (it == flows.end() || it->second.session != board->second.session)
        return false;
    }
    const Flow &its = flows.at(sceneId);
    if (!its.current.empty())
      return true;
    if ((its.change && !its.change->isHeld) || !its.wanted.empty()) {
      change.idle.erase(sceneId);
      return false;
    }
    const uint64_t steps = PhSceneBoard::stepCount(sceneId);
    return steps >=
           change.idle.try_emplace(sceneId, steps).first->second + kIdleSteps;
  }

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
    found[asset->id] = {asset->id,
                        path,
                        labelOf(path),
                        type && flow && type->isDerivedFrom(flow),
                        scenes().getSceneId(path),
                        PhAssetServer::resolveSource(*asset)};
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
    lookAgain(scenes().getSceneId(path));
}

void PhSceneDirector::Impl::lookAgain(const std::string &flowId) {
  if (const auto runtime = scenes().findRuntimeForSceneId(flowId))
    runtime->postTask([](PhScene &scene) {
      if (scene.sceneState() == PhScene::SceneState::Stopped)
        scene.previewExpressions();
    });
}

// A flow that does not play looks at itself only as it is edited: when one of
// its scenes has come to have something else to be wired with, it is told.
void PhSceneDirector::Impl::lookAtPins(const PhSceneDirector &director) {
  const auto now = Clock::now();
  if (previews.empty() || now - lookedAtPins < kLookAtPins)
    return;
  lookedAtPins = now;
  for (const auto &[flowId, plan] : previews) {
    if (flows.contains(flowId))
      continue;
    std::set<std::string> theirs(plan.alwaysOn.begin(), plan.alwaysOn.end());
    for (const PhSceneFlowState &state : plan.states)
      theirs.insert(state.scenes.begin(), state.scenes.end());
    std::string had;
    for (const std::string &id : theirs) {
      const PhScenePins pins = director.pinsOf(id);
      had += id + (pins.isKnown ? "\n" : "?\n");
      for (const PhScenePin &pin : pins.pins)
        had += pin.objectId + " " + pin.name + "\n";
    }
    if (std::string &before = previewPins[flowId]; before != had) {
      before = std::move(had);
      lookAgain(flowId);
    }
  }
}

void PhSceneDirector::Impl::findOffAir() {
  if (!airStale.exchange(false))
    return;
  std::set<std::string> theirs;
  std::set<std::string> on;
  std::unordered_set<std::string> theirScenes;
  for (const auto &[_, flow] : flows) {
    theirs.insert(flow.plan.alwaysOn.begin(), flow.plan.alwaysOn.end());
    for (const PhSceneFlowState &state : flow.plan.states)
      theirs.insert(state.scenes.begin(), state.scenes.end());
    for (const auto &[asset, used] : flow.used) {
      theirs.insert(asset);
      theirScenes.insert(used.sceneId);
    }
    if (isOnAir(flow))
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
    played = std::move(theirScenes);
    if (offAir == off)
      return;
    offAir = std::move(off);
  }
  airChanged.notify({++airRevision});
}

// A scene that shows a flow waits for the ones it shows, as for any other whose
// picture it has. Not for the one that is made ready: that is not there yet.
void PhSceneDirector::Impl::findEdges() {
  std::vector<PhSceneDependency> found;
  for (const auto &[_, flow] : flows)
    for (const std::string &viewer : PhSceneProgram::viewersOf(flow.id))
      for (const PhScenePicture *picture : {&flow.picture, &flow.before})
        if (!picture->isEmpty() && picture->sceneId != viewer)
          found.push_back({.upstreamSceneId = picture->sceneId,
                           .downstreamSceneId = viewer,
                           .kind = PhSceneDependencyKind::Program,
                           .viaId = flow.id,
                           .viaName = flow.name});
  findWires(found);
  std::vector<std::string> now;
  for (const PhSceneDependency &edge : found)
    now.push_back(std::format("{} {} {} {} {}", edge.upstreamSceneId,
                              edge.downstreamSceneId, edge.viaId,
                              static_cast<int>(edge.sync), edge.viaName));
  if (now == edges)
    return;
  edges = std::move(now);
  PhSceneBoard::setFlowEdges(std::move(found));
}

// Gives each Scene Input the picture it is wired to now, and adds to `found`
// who draws with whom by that.
void PhSceneDirector::Impl::findWires(std::vector<PhSceneDependency> &found) {
  std::vector<PhSceneWiring::Wire> now;
  // ⚠️ The first that says so counts: an input has one picture.
  const auto put = [&](const PhSceneWire &wire, const std::string &from,
                       const std::string &to) {
    if (from.empty() || to.empty() ||
        std::ranges::any_of(now, [&](const auto &each) {
          return each.sceneId == to && each.inputId == wire.input;
        }))
      return;
    PhScenePicture picture = wire.picture;
    picture.sceneId = from;
    found.push_back({.upstreamSceneId = from,
                     .downstreamSceneId = to,
                     .kind = PhSceneDependencyKind::Wire,
                     .viaId = wire.input,
                     .viaName = picture.label,
                     .sync = wire.sync});
    now.push_back({to, wire.input, std::move(picture)});
  };
  const auto openScene = [this](const std::string &id) {
    const auto known = asset(id);
    return known ? scenes().getSceneId(known->path) : std::string();
  };

  for (const auto &[_, flow] : flows) {
    const auto sceneOf = [&](const std::string &id) {
      const auto it = flow.used.find(id);
      return it != flow.used.end() ? it->second.sceneId : openScene(id);
    };
    for (const auto &[id, used] : flow.used) {
      // The state it is there for.
      const PhSceneFlowState *state =
          flow.onAir.contains(id) ? flow.state(flow.current)
          : used.isLeaving        ? flow.state(flow.former)
          : flow.change           ? flow.state(flow.change->stateId)
                                  : nullptr;
      if (state)
        for (const PhSceneWire &wire : state->wires)
          if (wire.to == id)
            put(wire, sceneOf(wire.from), used.sceneId);
      for (const PhSceneWire &wire : flow.plan.wires)
        if (wire.to == id)
          put(wire, sceneOf(wire.from), used.sceneId);
    }
  }
  std::erase_if(previews, [this](const auto &each) {
    const bool isGone = !scenes().hasSceneId(each.first);
    if (isGone)
      previewPins.erase(each.first);
    return isGone;
  });
  for (const auto &[flowId, plan] : previews) {
    if (flows.contains(flowId))
      continue;
    const auto putAll = [&](const std::vector<PhSceneWire> &wires) {
      for (const PhSceneWire &wire : wires)
        put(wire, openScene(wire.from), openScene(wire.to));
    };
    for (const PhSceneFlowState &state : plan.states)
      putAll(state.wires);
    putAll(plan.wires);
  }
  if (now == wiring)
    return;
  wiring = now;
  PhSceneWiring::publish(std::move(now));
}

// How it goes over to a state: as the way that was taken says, or the one there
// is from the state that is on.
PhSceneChange PhSceneDirector::Impl::howTo(const Flow &flow,
                                           const std::string &stateId,
                                           const std::string &wayId) const {
  const auto has = [](const std::vector<std::string> &ids,
                      const std::string &id) {
    return std::ranges::find(ids, id) != ids.end();
  };
  const PhSceneFlowWay *fromAny = nullptr;
  const PhSceneFlowWay *fromHere = nullptr;
  for (const PhSceneFlowWay &way : flow.plan.ways) {
    if (!wayId.empty() && way.id == wayId)
      return way.change;
    if (!has(way.to, stateId))
      continue;
    if (way.from.empty() && !fromAny)
      fromAny = &way;
    if (has(way.from, flow.current) && !fromHere)
      fromHere = &way;
  }
  const PhSceneFlowWay *way = fromHere ? fromHere : fromAny;
  return way && !flow.current.empty() ? way->change : PhSceneChange{};
}

// What is to be seen of the state that is made ready.
PhScenePicture PhSceneDirector::Impl::pictureOf(const Flow &flow) const {
  const PhSceneFlowState *state = flow.state(flow.change->stateId);
  if (!state)
    return {};
  std::optional<PhScenePicture> canvas, camera;
  for (const std::string &asset : state->scenes) {
    const auto used = flow.used.find(asset);
    if (used == flow.used.end())
      continue;
    // What a flow shows is as good as a canvas.
    if (const auto known = this->asset(asset); known && known->isFlow) {
      const PhScenePicture program{.sceneId = used->second.sceneId,
                                   .label = known->label,
                                   .flowId = used->second.sceneId};
      if (state->picture == asset)
        return program;
      if (!canvas)
        canvas = program;
    }
    for (const PhScenePin &each : picturesOf(used->second.sceneId)) {
      const PhScenePicture picture = pictureAt(used->second.sceneId, each);
      if (!state->picture.empty() &&
          (each.nodeId == state->picture || picture.cameraId == state->picture))
        return picture;
      if (!picture.canvasId.empty() && !canvas)
        canvas = picture;
      if (!picture.cameraId.empty() && each.isSeenThrough && !camera)
        camera = picture;
    }
  }
  // One that plays with every state is none of its own, and may be what is
  // wired to be seen of it.
  if (!state->picture.empty())
    for (const std::string &asset : flow.plan.alwaysOn)
      if (const auto used = flow.used.find(asset); used != flow.used.end())
        for (const PhScenePin &each : picturesOf(used->second.sceneId))
          if (each.nodeId == state->picture || each.objectId == state->picture)
            return pictureAt(used->second.sceneId, each);
  if (!state->picture.empty())
    PH_LOG_WARN("Scene Flow '{}': the picture of '{}' is not in its scenes; "
                "the first there is stands in for it",
                flow.name, state->name);
  return canvas ? *canvas : camera.value_or(PhScenePicture{});
}

// To whoever shows it.
void PhSceneDirector::Impl::show(const Flow &flow) const {
  PhSceneProgram::publish(
      flow.id, flow.asset,
      {.on = flow.picture,
       .before = flow.before,
       .next = flow.change ? flow.change->picture : PhScenePicture{},
       .change = flow.how,
       .beginNs = flow.beginNs});
}

// The state a flow that begins is to have on again; empty for none.
std::string PhSceneDirector::Impl::lastStateOf(Flow &flow) {
  if (flow.asset.empty() || !begun.insert(flow.asset).second ||
      flow.plan.resume == PhSceneResume::Never || PhShowClock::isDriven() ||
      !doesResume())
    return {};
  // One within another goes on only where that one does.
  if (const auto outer = around(flow);
      !outer.empty() &&
      (outer.front()->resumedAt.empty() || outer.front()->entered > 0))
    return {};
  const auto kept = journal.kept(flow.asset);
  if (!kept || !flow.state(kept->stateId) ||
      (kept->isEnded && flow.plan.resume != PhSceneResume::Always))
    return {};
  if (kept->resumed >= kMostResumed) {
    PH_LOG_WARN("Scene Flow '{}': '{}' did not last {} times; it begins with "
                "its start",
                flow.name, flow.nameOf(kept->stateId), kept->resumed);
    return {};
  }
  flow.resumed = kept->isEnded ? 0 : kept->resumed + 1;
  journal.keep(flow.asset, {kept->stateId, flow.resumed, false});
  PH_LOG_INFO("Scene Flow '{}': goes on with '{}'", flow.name,
              flow.nameOf(kept->stateId));
  return kept->stateId;
}

void PhSceneDirector::Impl::keep(const Flow &flow) {
  if (flow.plan.resume != PhSceneResume::Never && !flow.asset.empty() &&
      !PhShowClock::isDriven() && doesResume())
    journal.keep(flow.asset, {flow.current, flow.resumed, false});
}

// `mutex` is held.
void PhSceneDirector::Impl::keepEnded(const Board &board) {
  if (resumes && board.plan.resume != PhSceneResume::Never &&
      !board.asset.empty() && !board.info.stateId.empty() &&
      !PhShowClock::isDriven())
    journal.keep(board.asset, {board.info.stateId, board.resumed, true});
}

void PhSceneDirector::Impl::write(const Flow &flow,
                                  PhSceneFlowJournal::Line line) {
  if (!flow.plan.isLogged || PhShowClock::isDriven())
    return;
  const auto known = asset(flow.asset);
  journal.write(known ? known->label : flow.name, std::move(line));
}

void PhSceneDirector::Impl::writeStopped(const Flow &flow) {
  write(flow,
        {.event = "stopped",
         .before = flow.nameOf(flow.current),
         .seconds =
             static_cast<double>(PhShowClock::now() - flow.enteredNs) * 1e-9});
}

void PhSceneDirector::Impl::step(Flow &flow) {
  if (flow.resumed > 0 && !flow.current.empty() &&
      PhShowClock::now() - flow.enteredNs > kLastedNs) {
    flow.resumed = 0;
    keep(flow);
  }
  if (flow.isChanging && PhShowClock::now() >= flow.overNs) {
    flow.isChanging = false;
    flow.before = {};
    show(flow);
  }
  // One that goes by another asks for what that one has next.
  if (const auto lead = leadOf(flow.id);
      lead && lead->turn != flow.followed && !lead->stateId.empty()) {
    flow.followed = lead->turn;
    flow.wanted = lead->stateId;
    flow.wantedBy = lead->wayId;
    flow.isOnlyReady = false;
  } else if (lead && lead->heldId != flow.heldThere &&
             (flow.wanted.empty() || flow.isOnlyReady)) {
    flow.heldThere = lead->heldId;
    if (lead->heldId.empty()) {
      letGo(flow, *this);
    } else {
      flow.wanted = lead->heldId;
      flow.wantedBy.clear();
      flow.isOnlyReady = true;
    }
  }
  // ⚠️ One change after the other: the scenes that are going may be the ones
  // that are wanted back, and they are still seen.
  // What is only to be made ready does not get in the way of what is to be on.
  if (!flow.wanted.empty() && !flow.isChanging &&
      !(flow.isOnlyReady && flow.change && !flow.change->isHeld))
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
  const std::string wayId = std::exchange(flow.wantedBy, {});
  const bool isHeld = std::exchange(flow.isOnlyReady, false);
  const PhSceneFlowState *state = flow.state(stateId);
  if (flow.change && flow.change->stateId == stateId) {
    if (std::exchange(flow.change->isHeld, isHeld) && !isHeld) {
      flow.change->wayId = wayId;
      flow.change->how = howTo(flow, stateId, wayId);
    }
    return;
  }
  if (!state) {
    if (leadOf(flow.id))
      flow.problem = "the machine it goes by is in a state it does not have";
    return;
  }
  if (flow.change)
    abandon(flow);
  flow.problem.clear();
  if (flow.current == stateId)
    return;

  Change change;
  change.stateId = stateId;
  change.wayId = wayId;
  // Unlike any other, also once the one that leads has been started anew.
  change.turn = static_cast<uint64_t>(PhHostClock::now());
  change.how = howTo(flow, stateId, wayId);
  change.isHeld = isHeld;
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
    if (!found || isIn(flow, id)) {
      const std::string why =
          found ? "'" + found->label + "' is the flow it is in itself"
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
  flow.change->deadline = endOf(kReadWait);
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
  case PhSceneFlowPhase::Changing:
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
      change.deadline = endOf(kLoadWait);
    }
    return;
  case PhSceneFlowPhase::Loading:
    if (!PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
            0ms) &&
        now < change.deadline)
      return;
    // Before they play: a picture takes some frames to come the first time, and
    // what is heard would be that far ahead.
    if (!change.isAskedFor) {
      change.isAskedFor = true;
      change.picture = pictureOf(flow);
      change.deadline = endOf(kSeeWait);
      show(flow);
    }
    if (!change.picture.isEmpty() &&
        !PhSceneProgram::isInHand(flow.id, change.picture)) {
      if (now < change.deadline)
        return;
      PH_LOG_WARN("Scene Flow '{}': '{}' did not come in time to be shown; "
                  "the state takes over without it",
                  flow.name, change.picture.label);
    }
    // Nor is it seen before what its scenes draw with of each other's is
    // there.
    if (now < change.deadline &&
        !std::ranges::all_of(
            change.scenes,
            [&](const std::string &id) {
              const auto used = flow.used.find(id);
              return used == flow.used.end() ||
                     PhSceneWiring::isInHand(used->second.sceneId);
            }))
      return;
    change.phase = PhSceneFlowPhase::Ready;
    [[fallthrough]];
  case PhSceneFlowPhase::Ready:
    if (change.isHeld)
      return;
    // Nor do they begin here before they do where it is led from.
    if (const auto lead = leadOf(flow.id);
        lead && lead->stateId == change.stateId && !lead->isStarted)
      return;
    startScenes(flow);
    change.phase = PhSceneFlowPhase::Starting;
    change.deadline = endOf(kStartWait);
    return;
  case PhSceneFlowPhase::Starting:
    for (const auto &[sceneId, seen] : change.steps)
      if (PhSceneBoard::stepCount(sceneId) <= seen ||
          !hasBegun(change, sceneId)) {
        if (!scenes().hasSceneId(sceneId))
          fail(flow, "a scene of it was closed");
        else if (now > change.deadline)
          fail(flow, "a scene of it does not play");
        return;
      }
    // A flow that could have no state on is as a scene that did not open.
    if (const PhSceneFlowState *state = flow.state(change.stateId))
      for (const std::string &id : state->scenes)
        if (const auto used = flow.used.find(id); used != flow.used.end())
          if (const auto its = flows.find(used->second.sceneId);
              its != flows.end() && its->second.current.empty() &&
              !its->second.problem.empty()) {
            fail(flow, "in '" + its->second.name + "', " + its->second.problem);
            return;
          }
    if (const auto lead = leadOf(flow.id);
        lead && lead->stateId == change.stateId) {
      change.takenNs = lead->takenNs;
      if (change.takenNs == 0)
        return;
    } else if (isLeading && change.takenNs == 0) {
      change.takenNs = PhShowClock::now() + kTellAheadNs;
    }
    if (PhShowClock::now() < change.takenNs)
      return;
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
      // To be faded in once its state takes over. Cut in, it is heard from its
      // very beginning.
      flow.change->started.insert(used.sceneId);
      fade(used.sceneId,
           flow.change->how.soundSeconds() > 0.0 || isHushed(flow)
               ? std::optional(PhAudioStem::Fade{.end = -PhAudioStem::kNever})
               : std::nullopt);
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
  const double stayed =
      before.empty()
          ? 0.0
          : static_cast<double>(PhShowClock::now() - flow.enteredNs) * 1e-9;
  if (flow.current != flow.resumedAt)
    flow.resumed = 0;
  keep(flow);
  write(flow, {.event = "entered",
               .state = flow.nameOf(flow.current),
               .before = flow.nameOf(before),
               .seconds = stayed});
  {
    std::lock_guard lock(mutex);
    if (const auto it = boards.find(flow.id);
        it != boards.end() && it->second.session == flow.session) {
      ++it->second.tallies[flow.current].visits;
      if (!before.empty())
        it->second.tallies[before].seconds += stayed;
    }
  }
  flow.by = change.wayId;
  flow.turn = change.turn;
  const PhSceneFlowState *left = flow.state(before);
  flow.former = before;
  flow.onAir = {change.scenes.begin(), change.scenes.end()};

  // With nobody to show it there is no picture to go over.
  const bool isShown = !PhSceneProgram::viewersOf(flow.id).empty();
  flow.how = change.how;
  if (change.picture.isSame(flow.picture))
    flow.how.look.kind = PhTransition::Cut;
  const int64_t now = PhShowClock::now();
  flow.beginNs = change.takenNs != 0 ? std::min(change.takenNs, now) : now;
  // How long it should have been on already.
  const double late = static_cast<double>(now - flow.beginNs) * 1e-9;
  const double sound = change.how.soundSeconds();
  const double seconds =
      std::max(isShown ? flow.how.pictureSeconds() : 0.0, sound);
  flow.overNs = flow.beginNs + static_cast<int64_t>(seconds * 1e9);
  flow.isChanging = seconds > 0.0;
  const PhScenePicture seen = std::exchange(flow.picture, change.picture);
  flow.before =
      isShown && flow.how.pictureSeconds() > 0.0 ? seen : PhScenePicture{};
  show(flow);

  const double soonest = mixNow() + PhShowClock::lead(kFadeLead);
  const double mix = soonest - late;
  for (const std::string &sceneId : change.started)
    if (sound > 0.0 && !isHushed(flow))
      fadeAll(sceneId, PhAudioStem::Fade{.begin = mix, .fadeIn = sound});
  for (auto &[id, used] : flow.used)
    if (!flow.onAir.contains(id) && !used.isLeaving) {
      used.isLeaving = true;
      used.leave = left ? left->onLeave : PhSceneLeave::Stop;
      // Who would be in a state of a flow that stands still?
      if (used.leave == PhSceneLeave::Pause && flows.contains(used.sceneId))
        used.leave = PhSceneLeave::Stop;
      used.leaveAt = updates + kLeaveAfter;
      used.leaveNs = flow.overNs + (isShown ? kLookAwayNs : 0);
      const double out = std::max(sound, PhAudioStem::kCut);
      const double end = std::max(mix + out, soonest + PhAudioStem::kCut);
      if (!isOnElsewhere(flow, id))
        fadeAll(used.sceneId, PhAudioStem::Fade{.end = end, .fadeOut = out});
    }
  flow.enteredNs = flow.beginNs;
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
      it->second.leaveNs = 0;
    }
  flow.change.reset();
  show(flow);
  airStale = true;
}

void PhSceneDirector::Impl::fail(Flow &flow, std::string why) {
  const std::string stateId = flow.change->stateId;
  const bool wasHeld = flow.change->isHeld;
  abandon(flow);
  flow.problem = "'" + flow.nameOf(stateId) +
                 (wasHeld ? "' did not get ready: " : "' did not come: ") + why;
  PH_LOG_WARN("Scene Flow '{}': {}", flow.name, flow.problem);
  write(flow, {.event = wasHeld ? "not ready" : "failed",
               .state = flow.nameOf(stateId),
               .message = why});
  tell(flow,
       wasHeld ? PhSceneFlowEventKind::Unready : PhSceneFlowEventKind::Failed,
       stateId, std::move(why));
}

void PhSceneDirector::Impl::letGo(Flow &flow, Impl &impl) {
  if (std::exchange(flow.isOnlyReady, false))
    flow.wanted.clear();
  if (flow.change && flow.change->isHeld)
    impl.abandon(flow);
}

// Has something done to a flow that goes by itself. False when nothing of that
// name does.
bool PhSceneDirector::Impl::reach(const std::string &flowId,
                                  std::function<void(Impl &, Flow &)> work) {
  if (leadOf(flowId))
    return false;
  order([flowId, work = std::move(work)](Impl &impl) {
    if (const auto it = impl.flows.find(flowId);
        it != impl.flows.end() && !impl.leadOf(flowId))
      work(impl, it->second);
  });
  return true;
}

// One in an update, as with opening them.
void PhSceneDirector::Impl::leaveNext(Flow &flow) {
  for (const auto &[id, used] : flow.used)
    if (used.isLeaving && updates >= used.leaveAt &&
        PhShowClock::now() >= used.leaveNs &&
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
    fade(used.sceneId, std::nullopt);
    return;
  }
  if (!isOn)
    server.stopScene(used.sceneId);
  // Whoever plays it next hears it.
  fade(used.sceneId, std::nullopt);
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
        it != flow.used.end() && isOver(it->second.sceneId)) {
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
      write(flow, {.event = "failed",
                   .state = flow.nameOf(flow.current),
                   .message = why});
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
  writeStopped(flow);
  for (const auto &[id, used] : flow.used) {
    // ⚠️ One that no longer answers would hold this thread for good.
    if (isSilent(used.sceneId, kSlowNs))
      continue;
    if (used.isStarted && !isOnElsewhere(flow, id))
      server.stopScene(used.sceneId);
    // ⚠️ With it, not once it has said so: there may be no other update.
    if (used.isStarted && !isOnElsewhere(flow, id))
      if (auto within = flows.extract(used.sceneId)) {
        PhSceneProgram::forget(used.sceneId);
        finish(within.mapped());
      }
    fade(used.sceneId, std::nullopt);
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
    _impl->sceneOpened =
        scenes->opened().connect([impl = _impl.get()](const auto &) {
          impl->airStale = true;
          impl->assetsStale = true;
        });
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
  for (const auto &[_, flow] : _impl->flows)
    _impl->writeStopped(flow);
  _impl->flows.clear();
  _impl->begun.clear();
  _impl->edges.clear();
  _impl->wiring.clear();
  _impl->previews.clear();
  _impl->previewPins.clear();
  PhSceneProgram::forgetAll();
  PhSceneWiring::publish({});
  PhSceneBoard::setFlowEdges({});
  {
    std::lock_guard lock(_impl->files->mutex);
    _impl->files->entries.clear();
  }
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[_, board] : _impl->boards)
      _impl->keepEnded(board);
    _impl->orders.clear();
    _impl->boards.clear();
    _impl->offAir.clear();
    _impl->played.clear();
    _impl->followed.clear();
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
    {
      std::lock_guard lock(impl.mutex);
      for (const auto &[id, asset] : impl.assets)
        if (asset.isFlow && asset.sceneId == flowId)
          flow.asset = id;
    }
    impl.write(flow, {.event = "started"});
    flow.wanted = flow.resumedAt = impl.lastStateOf(flow);
    // ⚠️ Before anything comes of it: the flow is to know which state failed.
    impl.publish(flow);
    impl.show(flow);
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

void PhSceneDirector::setPreview(const std::string &flowId,
                                 PhSceneFlowPlan plan) {
  _impl->order([flowId, plan = std::move(plan)](Impl &impl) {
    impl.previews.insert_or_assign(flowId, plan);
  });
}

void PhSceneDirector::end(const std::string &flowId) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto it = _impl->boards.find(flowId);
    if (it == _impl->boards.end())
      return;
    _impl->keepEnded(it->second);
    _impl->boards.erase(it);
  }
  _impl->order([flowId](Impl &impl) {
    const auto it = impl.flows.find(flowId);
    if (it == impl.flows.end())
      return;
    Flow flow = std::move(it->second);
    impl.flows.erase(it);
    PhSceneProgram::forget(flowId);
    impl.finish(flow);
    impl.airStale = true;
  });
}

void PhSceneDirector::enter(const std::string &flowId,
                            const std::string &stateId,
                            const std::string &wayId) {
  if (stateId.empty())
    return;
  _impl->reach(flowId, [stateId, wayId](Impl &, Flow &flow) {
    flow.wanted = stateId;
    flow.wantedBy = wayId;
    flow.isOnlyReady = false;
  });
}

std::vector<PhSceneFlowInfo> PhSceneDirector::flows() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhSceneFlowInfo> infos;
  for (const auto &[_, board] : _impl->boards) {
    infos.push_back(board.info);
    if (!board.info.stateId.empty())
      infos.back().seconds =
          static_cast<double>(PhShowClock::now() - board.enteredNs) * 1e-9;
  }
  return infos;
}

std::vector<PhSceneFlowTally>
PhSceneDirector::tallies(const std::string &flowId) const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhSceneFlowTally> all;
  const auto it = _impl->boards.find(flowId);
  if (it == _impl->boards.end())
    return all;
  const Board &board = it->second;
  for (const PhSceneFlowState &state : board.plan.states) {
    PhSceneFlowTally &tally =
        all.emplace_back(PhSceneFlowTally{state.id, state.name});
    if (const auto known = board.tallies.find(state.id);
        known != board.tallies.end()) {
      tally.visits = known->second.visits;
      tally.seconds = known->second.seconds;
    }
    if (state.id == board.info.stateId)
      tally.seconds +=
          static_cast<double>(PhShowClock::now() - board.enteredNs) * 1e-9;
  }
  return all;
}

void PhSceneDirector::setResumes(bool resumes) {
  std::lock_guard lock(_impl->mutex);
  _impl->resumes = resumes;
}

std::optional<std::string>
PhSceneDirector::beginsAt(const std::string &flowId) const {
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->boards.find(flowId);
  return it != _impl->boards.end() && it->second.isKnown
             ? std::optional(it->second.resumedAt)
             : std::nullopt;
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

// The flow with this id and the state of it with this name or id; empty ones
// when there is none. Without an id, as goTo says.
std::pair<std::string, std::string>
PhSceneDirector::Impl::named(const std::string &state,
                             const std::string &flowId) const {
  std::lock_guard lock(mutex);
  const auto stateOf = [&](const Board &board) {
    for (const PhSceneFlowState &each : board.plan.states)
      if (each.id == state || each.name == state)
        return each.id;
    return std::string();
  };
  std::string inFlow = flowId;
  if (flowId.empty())
    for (const auto &[id, board] : boards)
      if (boards.size() == 1 || (board.isKnown && board.info.within.empty())) {
        if (!inFlow.empty())
          return {};
        inFlow = id;
      }
  const auto it = boards.find(inFlow);
  if (it == boards.end())
    return {};
  std::string stateId = stateOf(it->second);
  if (stateId.empty() && flowId.empty() && !state.empty())
    for (const auto &[id, board] : boards)
      if (std::string found = stateOf(board); !found.empty())
        return {id, std::move(found)};
  return {std::move(inFlow), std::move(stateId)};
}

bool PhSceneDirector::goTo(const std::string &state,
                           const std::string &flowId) {
  const auto [inFlow, stateId] = _impl->named(state, flowId);
  // One that goes by another machine is led there.
  if (stateId.empty() || isFollowing(inFlow))
    return false;
  enter(inFlow, stateId);
  return true;
}

bool PhSceneDirector::prepare(const std::string &state,
                              const std::string &flowId) {
  const auto [inFlow, stateId] = _impl->named(state, flowId);
  if (stateId.empty() || !_impl->reach(inFlow, [stateId](Impl &, Flow &flow) {
        // What is asked for to be on counts before this.
        if (!flow.wanted.empty() && !flow.isOnlyReady)
          return;
        flow.wanted = stateId;
        flow.wantedBy.clear();
        flow.isOnlyReady = true;
      }))
    return false;
  // Said at once: it may be taken with the next call.
  std::lock_guard lock(_impl->mutex);
  if (const auto it = _impl->boards.find(inFlow); it != _impl->boards.end())
    if (PhSceneFlowInfo &info = it->second.info;
        (info.nextId.empty() || info.isHeld) && info.stateId != stateId) {
      info.nextId = stateId;
      info.isHeld = true;
    }
  return true;
}

bool PhSceneDirector::take(const std::string &flowId) {
  const std::string inFlow = _impl->named({}, flowId).first;
  const auto info = find(inFlow);
  return info && info->isHeld && _impl->reach(inFlow, [](Impl &, Flow &flow) {
    if (flow.isOnlyReady) {
      flow.isOnlyReady = false;
    } else if (flow.change && flow.change->isHeld && flow.wanted.empty()) {
      flow.wanted = flow.change->stateId;
      flow.wantedBy.clear();
    }
  });
}

bool PhSceneDirector::letGo(const std::string &flowId) {
  const std::string inFlow = _impl->named({}, flowId).first;
  return !inFlow.empty() && _impl->reach(inFlow, [](Impl &impl, Flow &flow) {
    Impl::letGo(flow, impl);
  });
}

bool PhSceneDirector::isOffAir(const std::string &sceneId) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->offAir.contains(sceneId);
}

bool PhSceneDirector::isPlayedByFlow(const std::string &sceneId) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->played.contains(sceneId);
}

void PhSceneDirector::setLeading(bool leads) { _impl->isLeading = leads; }

std::map<std::string, PhSceneFlowLead> PhSceneDirector::leads() const {
  std::map<std::string, PhSceneFlowLead> leads;
  for (const auto &[id, flow] : _impl->flows) {
    const bool isHeld = flow.change && flow.change->isHeld;
    if (flow.change && !isHeld)
      leads[id] = {.stateId = flow.change->stateId,
                   .wayId = flow.change->wayId,
                   .turn = flow.change->turn,
                   .isStarted =
                       flow.change->phase == PhSceneFlowPhase::Starting,
                   .takenNs = flow.change->takenNs};
    else if (!flow.current.empty())
      leads[id] = {.stateId = flow.current,
                   .wayId = flow.by,
                   .turn = flow.turn,
                   .isStarted = true,
                   .takenNs = flow.beginNs};
    if (isHeld)
      leads[id].heldId = flow.change->stateId;
  }
  return leads;
}

void PhSceneDirector::follow(std::map<std::string, PhSceneFlowLead> leads) {
  std::lock_guard lock(_impl->mutex);
  _impl->followed = std::move(leads);
}

bool PhSceneDirector::isFollowing(const std::string &flowId) const {
  return _impl->leadOf(flowId).has_value();
}

PhSignal<PhSceneAirEvent> &PhSceneDirector::airChanged() {
  return _impl->airChanged;
}

std::optional<PhSceneAssetInfo>
PhSceneDirector::findSceneAsset(const std::string &id) const {
  return _impl->asset(id);
}

std::optional<PhSceneAssetInfo>
PhSceneDirector::findSceneAssetOfScene(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;
  std::lock_guard lock(_impl->mutex);
  for (const auto &[id, asset] : _impl->assets)
    if (asset.sceneId == sceneId)
      return asset;
  return std::nullopt;
}

std::string PhSceneDirector::sceneOptions() const {
  return _impl->options(false);
}

std::string PhSceneDirector::flowOptions(const std::string &but) const {
  return _impl->options(true, but);
}

std::string
PhSceneDirector::pictureOptions(const std::vector<std::string> &scenes) const {
  std::string options;
  for (const std::string &id : scenes)
    if (const auto asset = findSceneAsset(id); asset && asset->isFlow)
      options += "\n" + id + "\t" + asset->label;
    else if (asset && !asset->sceneId.empty())
      for (const PhScenePin &each : picturesOf(asset->sceneId))
        options += "\n" + each.nodeId + "\t" + each.label;
  return options;
}

PhScenePins PhSceneDirector::pinsOf(const std::string &assetId) const {
  const auto known = _impl->asset(assetId);
  if (!known)
    return {};
  if (!known->sceneId.empty())
    for (const PhSceneBoard::SceneEntry &scene : PhSceneBoard::scenes())
      if (scene.id == known->sceneId && scene.directory)
        return {true, phPinsOfScene(known->sceneId)};

  PinFiles &files = *_impl->files;
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  std::lock_guard lock(files.mutex);
  PinFiles::Entry &entry = files.entries[assetId];
  if (entry.file != known->file) {
    entry = {};
    entry.file = known->file;
  }
  const auto now = Clock::now();
  if (!resources || entry.isReading ||
      (entry.looked != Clock::time_point{} && now - entry.looked < kLookAtFile))
    return entry.pins;
  entry.looked = now;
  entry.isReading = true;
  resources->runInBackground([shared = _impl->files, assetId, file = entry.file,
                              written = entry.written,
                              isKnown = entry.pins.isKnown] {
    std::error_code ignored;
    const auto time =
        std::filesystem::last_write_time(PhFilePath::fromUtf8(file), ignored);
    std::vector<PhScenePin> pins;
    const bool isRead =
        (!isKnown || time != written) && phPinsInFile(file, pins);
    std::lock_guard lock(shared->mutex);
    const auto it = shared->entries.find(assetId);
    if (it == shared->entries.end() || it->second.file != file)
      return;
    it->second.isReading = false;
    if (!isRead)
      return;
    it->second.written = time;
    it->second.pins = {true, std::move(pins)};
  });
  return entry.pins;
}

std::string PhSceneDirector::Impl::options(bool isFlow,
                                           const std::string &but) const {
  std::vector<std::pair<std::string, std::string>> byLabel;
  {
    std::lock_guard lock(mutex);
    for (const auto &[id, asset] : assets)
      if (asset.isFlow == isFlow && id != but)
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
    isBusy |= flow.isChanging ||
              (flow.change && flow.change->phase != PhSceneFlowPhase::Reading &&
               flow.change->phase != PhSceneFlowPhase::Ready) ||
              std::ranges::any_of(flow.used, [](const auto &each) {
                return each.second.isLeaving;
              });
  }
  impl.findOffAir();
  impl.findEdges();
  impl.lookAtPins(*this);
  impl.isBusy = isBusy;
}

bool PhSceneDirector::isBusy() const { return _impl->isBusy; }

bool PhSceneDirector::isPreparing() const {
  return _impl->isPreparing(nullptr);
}
bool PhSceneDirector::isPreparing(const Entered &since) const {
  return _impl->isPreparing(&since);
}

bool PhSceneDirector::isStarting() const {
  return std::ranges::any_of(_impl->flows, [](const auto &each) {
    const auto &change = each.second.change;
    return change && change->phase == PhSceneFlowPhase::Starting;
  });
}

PhSceneDirector::Entered PhSceneDirector::entered() const {
  Entered entered;
  for (const auto &[id, flow] : _impl->flows)
    entered[id] = flow.entered;
  return entered;
}

bool PhSceneDirector::Impl::isPreparing(const Entered *since) const {
  {
    std::lock_guard lock(mutex);
    if (!orders.empty())
      return true;
  }
  return std::ranges::any_of(flows, [&](const auto &each) {
    const Flow &flow = each.second;
    if (since) {
      const auto before = since->find(each.first);
      if (flow.entered != (before != since->end() ? before->second : 0))
        return false;
    }
    return (flow.change && !(flow.change->isHeld &&
                             flow.change->phase == PhSceneFlowPhase::Ready)) ||
           (!flow.wanted.empty() && !flow.isChanging);
  });
}

PH_REGISTRATION {
  PhEnum<PhSceneLeave>("SceneLeave")
      .module("Scene")
      .value("Stop", PhSceneLeave::Stop)
      .value("Pause", PhSceneLeave::Pause)
      .value("Close", PhSceneLeave::Close);
  PhEnum<PhSceneResume>("SceneResume")
      .module("Scene")
      .value("Never", PhSceneResume::Never)
      .value("AfterFailure", PhSceneResume::AfterFailure)
      .value("Always", PhSceneResume::Always);
  PhType<PhSceneFlowTally>("SceneFlowTally")
      .module("Scene")
      .constructor<>()
      .property("stateId", &PhSceneFlowTally::stateId)
      .property("state", &PhSceneFlowTally::state)
      .property("visits", &PhSceneFlowTally::visits)
      .meta(PhMeta::Description, "How often it was entered.")
      .property("seconds", &PhSceneFlowTally::seconds)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "For how long it was on, in all.");
  PhEnum<PhSceneFlowPhase>("SceneFlowPhase")
      .module("Scene")
      .value("Settled", PhSceneFlowPhase::Settled)
      .value("Reading", PhSceneFlowPhase::Reading)
      .value("Opening", PhSceneFlowPhase::Opening)
      .value("Loading", PhSceneFlowPhase::Loading)
      .value("Ready", PhSceneFlowPhase::Ready)
      .value("Starting", PhSceneFlowPhase::Starting)
      .value("Changing", PhSceneFlowPhase::Changing);

  PhType<PhSceneFlowInfo>("SceneFlowInfo")
      .module("Scene")
      .constructor<>()
      .property("flowId", &PhSceneFlowInfo::flowId)
      .meta(PhMeta::Description, "The id of the Scene Flow's scene.")
      .property("name", &PhSceneFlowInfo::name)
      .property("within", &PhSceneFlowInfo::within)
      .meta(PhMeta::Description,
            "The flow it is a scene of, by the id of that one's; empty for "
            "none.")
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
      .property("isHeld", &PhSceneFlowInfo::isHeld)
      .meta(PhMeta::Description,
            "Whether that one waits for take() once it is ready.")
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
      .method("tallies", &PhSceneDirector::tallies)
      .params({"flowId"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The states of a Scene Flow that plays: how often each was entered "
            "since it began, and for how long it was on.")
      .method("goTo", &PhSceneDirector::goTo)
      .params({"state", "flowId"})
      .meta(PhMeta::Description,
            "Have a state of a Scene Flow on next, by its name or id. flowId "
            "may be empty when one flow plays, whatever is within it. The "
            "state that is on stays on "
            "until that one is ready; flows() tells when. False when there is "
            "no such state.")
      .method("prepare", &PhSceneDirector::prepare)
      .params({"state", "flowId"})
      .meta(PhMeta::Description,
            "Make a state ready and have it wait: its scenes are open and have "
            "not begun, and a Program layer that shows the Preview has their "
            "picture. take() has it on. False when there is no such state.")
      .method("take", &PhSceneDirector::take)
      .params({"flowId"})
      .meta(PhMeta::Description,
            "Have the state that was made ready on. False when there is none.")
      .method("letGo", &PhSceneDirector::letGo)
      .params({"flowId"})
      .meta(PhMeta::Description,
            "Let go of the state that was made ready; what is on stays.")
      .method("isOffAir", &PhSceneDirector::isOffAir)
      .params({"sceneId"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Whether a scene waits for its turn in a Scene Flow, and so "
            "reaches no output now.");
}
