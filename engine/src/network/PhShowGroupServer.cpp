#include "network/PhShowGroupServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhVersion.hpp"
#include "network/PhShowFlows.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhShowMusic.hpp"
#include "network/PhShowVariables.hpp"
#include "os/PhFilePath.hpp"
#include "output/PhOutputServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;

// As it was launched, over what the settings say.
PhShowGroup::Options wanted() {
  PhShowGroup::Options options;
  if (const auto *settings = PhSettingsServer::section<PhShowGroupSettings>()) {
    options.role = settings->role;
    options.leader = settings->leader;
    options.port = settings->port;
  }
  const PhEngineConfig &config = PhEngine::instance().config();
  if (config.showRole)
    options.role = *config.showRole;
  if (!config.showLeader.empty())
    options.leader = config.showLeader;
  options.name = phShowMachineName();
  // A movie is made frame by frame, by nobody's clock but its own.
  if (PhShowClock::isDriven())
    options.role = PhShowRole::Off;
  if (options.role != PhShowRole::Off)
    options.passphrase = phSecret(PhShowGroupSettings::kSecret).value_or("");
  return options;
}

// Where an asset the project names is on this machine, as scenes are opened.
std::string pathHere(const std::string &named) {
  std::string path =
      PhFilePath::toUtf8(PhFilePath::resolve(named).lexically_normal());
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

bool isSame(const PhShowGroup::Options &a, const PhShowGroup::Options &b) {
  return a.role == b.role && a.name == b.name && a.leader == b.leader &&
         a.port == b.port && a.passphrase == b.passphrase;
}

PhShowCondition condition() {
  auto &engine = PhEngine::instance();
  PhShowCondition now;
  now.version = PhVersion::version();
  if (const PhProject *project = engine.project())
    now.project = project->name();
  if (const auto *scenes = engine.findSubsystem<PhSceneServer>()) {
    float least = 2.0f;
    for (const PhSceneInfo &scene : scenes->sceneInfos()) {
      if (scene.state != PhScene::SceneState::Running || !scene.plays)
        continue;
      ++now.scenes;
      now.isLate |= scene.isLate;
      const float part =
          scene.targetFps > 0.0f ? scene.currentFps / scene.targetFps : 1.0f;
      if (part < least) {
        least = part;
        now.fps = scene.currentFps;
        now.targetFps = scene.targetFps;
      }
    }
  }
  if (const auto *outputs = engine.findSubsystem<PhOutputServer>())
    for (const PhOutputStats &output : outputs->outputStats())
      now.dropped += output.droppedFrames;
  return now;
}

} // namespace

std::string phShowMachineName() {
  const std::string &launched = PhEngine::instance().config().machine;
  if (!launched.empty())
    return launched;
  const auto *settings = PhSettingsServer::section<PhShowGroupSettings>();
  return settings ? settings->machine : std::string();
}

struct PhShowGroupServer::Impl {
  mutable std::mutex mutex;
  std::shared_ptr<PhShowGroup> group;
  PhShowGroup::Options options;
  Clock::time_point nextLook{};
  std::map<std::string, PhShowGroupServer::Place> places; // by scene ids

  // The main thread's own.
  std::map<uint64_t, uint64_t> runs; // of the leader's scenes, begun here
  std::map<uint64_t, Clock::time_point> asked; // to be opened
  PhShowVariables variables;
  PhShowMusic music;
  PhShowFlows flows;
  PhShowFlows::Paths flowPaths;

  void findPlaces(const std::vector<PhSceneInfo> &scenes);
  void playAlong(const PhShowGroup &joined,
                 const std::vector<PhSceneInfo> &scenes);

  void leave() {
    PhShowClock::shareContent({});
    std::shared_ptr<PhShowGroup> before;
    {
      std::lock_guard lock(mutex);
      before = std::exchange(group, nullptr);
      places.clear();
    }
    runs.clear();
    asked.clear();
    variables.leave();
    music.leave();
    if (before)
      flows.leave();
  }
};

PhShowGroupServer::PhShowGroupServer() : _impl(std::make_unique<Impl>()) {}
PhShowGroupServer::~PhShowGroupServer() { _impl->leave(); }

bool PhShowGroupServer::initialize() {
  update();
  return true;
}

void PhShowGroupServer::finalize() { _impl->leave(); }

void PhShowGroupServer::Impl::findPlaces(
    const std::vector<PhSceneInfo> &scenes) {
  const auto &director = PhEngine::instance().getSubsystem<PhSceneDirector>();
  std::map<std::string, Place> now;
  for (const PhSceneInfo &scene : scenes) {
    const std::string path = PhFilePath::shorten(scene.name);
    // One from outside the project is another on each machine.
    if (scene.plays && PhFilePath::hasVirtualPrefix(path))
      now[scene.id] = {phShowKey(path), path,
                       director.isPlayedByFlow(scene.id)};
  }
  flowPaths.clear();
  for (const PhSceneFlowInfo &flow : director.flows())
    if (const auto place = now.find(flow.flowId); place != now.end())
      flowPaths[flow.flowId] = place->second.path;
  std::lock_guard lock(mutex);
  places.swap(now);
}

// The scenes run, stand and start anew as the leader's do.
void PhShowGroupServer::Impl::playAlong(
    const PhShowGroup &joined, const std::vector<PhSceneInfo> &scenes) {
  auto &server = PhEngine::instance().getSubsystem<PhSceneServer>();
  using There = PhShowScene::State;
  using Here = PhScene::SceneState;
  const auto theirs = joined.scenes();
  for (const PhShowScene &scene : theirs) {
    // Started and stopped by its flow, which goes as the leader's does.
    if (scene.isInFlow)
      continue;
    const auto here = std::ranges::find_if(scenes, [&](const PhSceneInfo &one) {
      const auto place = places.find(one.id);
      return place != places.end() && place->second.key == scene.key;
    });
    const bool plays =
        scene.state == There::Running || scene.state == There::Paused;
    if (here == scenes.end()) {
      const auto now = Clock::now();
      if (!plays || (asked.contains(scene.key) && now < asked[scene.key]))
        continue;
      asked[scene.key] = now + std::chrono::seconds(10);
      const std::string path = pathHere(scene.path);
      if (PhEngine::instance().getSubsystem<PhAssetServer>().findByPath(path))
        server.openSceneAssetInBackground(path);
      else
        PH_LOG_WARN("Show Group: the leader plays '{}', which this project "
                    "does not have",
                    scene.path);
      continue;
    }
    if (const auto place = places.find(here->id);
        place != places.end() && place->second.isInFlow)
      continue;
    if (!plays) {
      if (here->state != Here::Stopped)
        server.stopScene(here->id);
      runs.erase(scene.key);
      continue;
    }
    if (here->state != Here::Stopped && runs[scene.key] != scene.run)
      server.stopScene(here->id);
    if (here->state == Here::Stopped || runs[scene.key] != scene.run) {
      if (auto runtime = server.findRuntimeForSceneId(here->id);
          runtime && server.threadsScenes())
        runtime->setThreaded(true);
      server.startScene(here->id);
      runs[scene.key] = scene.run;
    } else if (here->state == Here::Paused && scene.state == There::Running) {
      server.resumeScene(here->id);
    } else if (here->state == Here::Running && scene.state == There::Paused) {
      server.pauseScene(here->id);
    }
  }
}

PhShowGroupServer::Place
PhShowGroupServer::placeOf(const std::string &sceneId) const {
  std::lock_guard lock(_impl->mutex);
  const auto found = _impl->places.find(sceneId);
  return found == _impl->places.end() ? Place{} : found->second;
}

void PhShowGroupServer::update() {
  if (const auto joined = group()) {
    // Before the scenes: what starts here finds the leader's values.
    if (joined->leads()) {
      _impl->variables.lead(*joined);
      _impl->music.lead(*joined);
    } else {
      _impl->variables.follow(*joined);
      _impl->music.follow(*joined);
    }
    if (const auto *server =
            PhEngine::instance().findSubsystem<PhSceneServer>()) {
      const auto scenes = server->sceneInfos();
      _impl->findPlaces(scenes);
      if (joined->leads()) {
        _impl->flows.lead(*joined, _impl->flowPaths);
      } else {
        _impl->playAlong(*joined, scenes);
        _impl->flows.follow(*joined, _impl->flowPaths);
      }
    }
  }

  // Nothing else of it changes from one frame to the next.
  const auto now = Clock::now();
  if (now < _impl->nextLook)
    return;
  _impl->nextLook = now + std::chrono::milliseconds(500);

  PhShowGroup::Options options = wanted();
  if (!isSame(options, _impl->options)) {
    _impl->leave();
    _impl->options = options;
    if (options.role != PhShowRole::Off) {
      options.contentOriginNs = PhShowClock::contentOrigin();
      auto group = std::make_shared<PhShowGroup>(std::move(options));
      if (_impl->options.role == PhShowRole::Follower)
        PhShowClock::shareContent(
            [group](int64_t showNs) { return group->contentSeconds(showNs); });
      std::lock_guard lock(_impl->mutex);
      _impl->group = std::move(group);
    }
  }
  if (const auto joined = group())
    joined->setCondition(condition());
}

std::shared_ptr<PhShowGroup> PhShowGroupServer::group() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->group;
}

PhShowGroupState PhShowGroupServer::state() const {
  const auto joined = group();
  return joined ? joined->state() : PhShowGroupState::Off;
}

std::vector<PhShowMachine> PhShowGroupServer::machines() const {
  const auto joined = group();
  return joined ? joined->machines() : std::vector<PhShowMachine>();
}

std::string PhShowGroupServer::status() const {
  const auto joined = group();
  if (!joined)
    return "This machine plays by itself";
  const std::string problem = joined->problem();
  if (joined->state() == PhShowGroupState::Failed) {
    std::lock_guard lock(_impl->mutex);
    return _impl->options.passphrase.empty()
               ? phNoSecretMessage(PhShowGroupSettings::kSecret)
               : problem;
  }
  if (!problem.empty())
    return problem;
  const auto all = joined->machines();
  std::string leader;
  size_t followers = 0, gone = 0;
  for (const PhShowMachine &machine : all) {
    if (machine.role == PhShowRole::Leader)
      leader = machine.name;
    else if (!machine.isHere)
      ++(machine.isPresent ? followers : gone);
  }
  switch (joined->state()) {
  case PhShowGroupState::Leading:
    if (gone > 0)
      return std::format("Leading {}; {} gone", followers, gone);
    return followers > 0 ? std::format("Leading {}", followers)
                         : "Leading; nobody follows yet";
  case PhShowGroupState::Looking:
    return "Looking for a leader";
  case PhShowGroupState::Following:
    return std::format("Following '{}'", leader);
  case PhShowGroupState::Alone:
    return std::format("'{}' is gone; going on alone", leader);
  case PhShowGroupState::Off:
  case PhShowGroupState::Failed:
    break;
  }
  return "Starting";
}

std::string PhShowGroupSettings::leaderOptions() const {
  std::string options = "\tFound by itself";
  std::set<std::string> names;
  if (const auto *show =
          PhEngine::instance().findSubsystem<PhShowGroupServer>())
    for (const PhShowMachine &one : show->machines())
      if (!one.isHere && !one.name.empty())
        names.insert(one.name);
  for (const std::string &name : names)
    options += "\n" + name;
  return options;
}

PH_REGISTRATION {
  PhEnum<PhShowRole>("ShowRole")
      .module("Network")
      .value("Off", PhShowRole::Off)
      .value("Leader", PhShowRole::Leader)
      .value("Follower", PhShowRole::Follower);

  PhEnum<PhShowGroupState>("ShowGroupState")
      .module("Network")
      .value("Off", PhShowGroupState::Off)
      .value("Failed", PhShowGroupState::Failed)
      .value("Leading", PhShowGroupState::Leading)
      .value("Looking", PhShowGroupState::Looking)
      .value("Following", PhShowGroupState::Following)
      .value("Alone", PhShowGroupState::Alone);

  PhType<PhShowCondition>("ShowCondition")
      .module("Network")
      .constructor<>()
      .property("project", &PhShowCondition::project)
      .property("version", &PhShowCondition::version)
      .property("scenes", &PhShowCondition::scenes)
      .meta(PhMeta::Description, "How many play")
      .property("fps", &PhShowCondition::fps)
      .meta(PhMeta::Description, "Of the scene that keeps up the least")
      .property("targetFps", &PhShowCondition::targetFps)
      .property("isLate", &PhShowCondition::isLate)
      .property("dropped", &PhShowCondition::dropped)
      .meta(PhMeta::Description, "Frames its outputs went without");

  PhType<PhShowMachine>("ShowMachine")
      .module("Network")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A machine of those that play one show, and how it is doing")
      .property("name", &PhShowMachine::name)
      .property("address", &PhShowMachine::address)
      .property("role", &PhShowMachine::role)
      .property("isHere", &PhShowMachine::isHere)
      .meta(PhMeta::Description, "This very machine")
      .property("isPresent", &PhShowMachine::isPresent)
      .property("heardAgo", &PhShowMachine::heardAgo)
      .property("clockMs", &PhShowMachine::clockMs)
      .meta(PhMeta::Description,
            "How far its clock may be from the leader's at the most; negative "
            "while it is not known")
      .property("roundTripMs", &PhShowMachine::roundTripMs)
      .property("condition", &PhShowMachine::condition)
      .property("remark", &PhShowMachine::remark)
      .meta(PhMeta::Description, "What to look into; empty when all is well");

  PhType<PhShowGroupServer>("ShowGroupServer")
      .module("Network")
      .base<PhSubsystem>()
      .typeMeta(PhMeta::Description,
                "This machine's place among those that play one show")
      .method("state", &PhShowGroupServer::state)
      .method("status", &PhShowGroupServer::status)
      .method("machines", &PhShowGroupServer::machines);

  PhType<PhShowGroupSettings>("ShowGroupSettings")
      .module("Network")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Output & Show")
      .typeMeta(PhMeta::Description,
                "Several machines that play one show together. One leads, and "
                "the others go by its clock.")
      .property("machine", &PhShowGroupSettings::machine)
      .meta(PhMeta::Description,
            "What this machine is called (Left, Stage). Output devices that "
            "name a machine go out on that one only.")
      .property("role", &PhShowGroupSettings::role)
      .meta(PhMeta::Description,
            "Leader for one machine of the group, Follower for the others. "
            "All of them need the same passphrase: the credential "
            "'show-group'.")
      .property("leader", &PhShowGroupSettings::leader)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "leaderOptions")
      .meta(PhMeta::Description,
            "For a follower: the name or address of the leader. Only needed "
            "where it is not found by itself, as on a network that carries no "
            "multicast.")
      .property("port", &PhShowGroupSettings::port)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The UDP port the leader is asked on; the same for all of them.")
      .method("leaderOptions", &PhShowGroupSettings::leaderOptions)
      .meta(PhMeta::ReadOnly);
}
