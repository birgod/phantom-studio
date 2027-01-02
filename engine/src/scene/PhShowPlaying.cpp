#include "scene/PhShowPlaying.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhDrift.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhTransportProvider.hpp"
#include "network/PhShowGroup.hpp"
#include "network/PhShowGroupServer.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

// What a movie needs to find its place in, and so what it is started ahead by.
constexpr double kStartLead = 0.1;
// How long one that was started is left alone, to be where it was put.
constexpr int64_t kSettleNs = 1'000'000'000;
// A scene's steps are this much longer or shorter at the most.
constexpr double kStretch = 0.1;

struct Player {
  uint64_t key = 0;
  PhTransport *transport = nullptr;
  PhTimelinePlayer *timeline = nullptr;
};

std::vector<Player> playersOf(const PhScene &scene) {
  std::vector<Player> players;
  for (PhObject *object : scene.collectObjects())
    if (auto *provider = dynamic_cast<PhTransportProvider *>(object))
      if (PhTransport *transport = provider->transport())
        players.push_back({phShowKey(object->id()), transport,
                           dynamic_cast<PhTimelinePlayer *>(transport)});
  return players;
}

} // namespace

struct PhShowPlaying::Impl {
  // The scene's, in the group it is in now; null where there is none.
  std::shared_ptr<PhShowGroup> group;
  PhShowGroupServer::Place place;

  // This run of the scene, unlike any other, and what its steps came to.
  uint64_t run = 0;
  double age = 0.0;
  // The group that was told of it, and as what: a scene that is closed is
  // called nothing any more.
  std::weak_ptr<PhShowGroup> told;
  PhShowGroupServer::Place toldAs;

  struct Seat {
    PhPlaybackState told = PhPlaybackState::Stopped;
    double toldAt = 0.0;
    bool isTold = false;   // to be where it is held
    bool isPlaced = false; // and started where it plays
    int64_t placedNs = 0;
    int64_t lookedNs = 0;
    PhDrift drift;
  };
  std::unordered_map<uint64_t, Seat> seats;

  void look(const PhScene &scene) {
    auto *server = PhEngine::instance().findSubsystem<PhShowGroupServer>();
    group = server ? server->group() : nullptr;
    place = group ? server->placeOf(scene.id()) : PhShowGroupServer::Place{};
    if (place.key == 0)
      group = nullptr;
  }
  std::optional<PhShowScene> followed() const {
    return group ? group->scene(place.key) : std::nullopt;
  }

  void put(PhTransport &transport, const PhShowPlayhead &head, Seat &seat,
           int64_t hereNs, int64_t leaderNs, PhAudioServer *audio);
};

PhShowPlaying::PhShowPlaying() : _impl(std::make_unique<Impl>()) {}
PhShowPlaying::~PhShowPlaying() {
  if (const auto group = _impl->told.lock()) {
    PhShowScene gone;
    gone.key = _impl->toldAs.key;
    gone.path = _impl->toldAs.path;
    gone.state = PhShowScene::State::Closed;
    group->publish(gone);
  }
}

double PhShowPlaying::begin(const PhScene &scene) {
  _impl->look(scene);
  _impl->age = 0.0;
  _impl->run = static_cast<uint64_t>(PhHostClock::now());
  _impl->seats.clear();
  const auto there = _impl->followed();
  if (there && there->state != PhShowScene::State::Stopped)
    _impl->age = std::max(
        0.0, there->ageAt(_impl->group->leaderTime(PhHostClock::now())));
  return _impl->age;
}

void PhShowPlaying::look(const PhScene &scene) { _impl->look(scene); }

double PhShowPlaying::step(double elapsed) {
  if (const auto there = _impl->followed();
      there && there->state == PhShowScene::State::Running) {
    const double behind =
        there->ageAt(_impl->group->leaderTime(PhHostClock::now())) -
        (_impl->age + elapsed);
    const double most = elapsed * kStretch;
    elapsed += std::clamp(behind, -most, most);
  }
  _impl->age += elapsed;
  return elapsed;
}

void PhShowPlaying::follow(PhScene &scene) {
  const auto there = _impl->followed();
  const auto players =
      there || !_impl->seats.empty() ? playersOf(scene) : std::vector<Player>();
  if (!there) {
    // By itself again, and it goes on.
    for (const Player &player : players)
      if (player.timeline)
        player.timeline->setLead(nullptr);
    _impl->seats.clear();
    return;
  }
  std::unordered_map<uint64_t, const PhShowPlayhead *> heads;
  for (const PhShowPlayhead &head : there->heads)
    heads.emplace(head.key, &head);
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  const int64_t hereNs = PhHostClock::now();
  const int64_t leaderNs = _impl->group->leaderTime(hereNs);
  for (const Player &player : players) {
    const auto found = heads.find(player.key);
    const PhShowPlayhead *head = found == heads.end() ? nullptr : found->second;
    Impl::Seat &seat = _impl->seats[player.key];
    if (!head || head->isConducted) {
      if (player.timeline)
        player.timeline->setLead(nullptr);
      seat = {};
      continue;
    }
    if (!player.timeline) {
      _impl->put(*player.transport, *head, seat, hereNs, leaderNs, audio);
      continue;
    }
    // It looks when it is evaluated, by its own clock.
    PhTimelinePlayer *timeline = player.timeline;
    timeline->setLead([timeline, head = *head, group = _impl->group] {
      const PhTimelinePlayer::Lead here = timeline->leads();
      const int64_t now = group->leaderTime(PhHostClock::now());
      return std::optional(
          PhTimelinePlayer::Lead{head.state, head.positionAt(now), here.clock,
                                 static_cast<double>(head.rate), head.loop});
    });
  }
}

void PhShowPlaying::Impl::put(PhTransport &transport,
                              const PhShowPlayhead &head, Seat &seat,
                              int64_t hereNs, int64_t leaderNs,
                              PhAudioServer *audio) {
  const double elapsed =
      seat.lookedNs ? static_cast<double>(hereNs - seat.lookedNs) * 1e-9 : 0.0;
  seat.lookedNs = hereNs;
  const PhPlayRange range = transport.range();
  const double length = range.end;
  const double lap = range.end - range.start;
  if (!head.isPlaying()) {
    // It gets to its end by itself.
    if (head.state == PhPlaybackState::Ended && seat.isPlaced &&
        transport.isPlaying() && length > 0.0 &&
        length - transport.position() < PhDrift::kFarOff)
      return;
    const bool isNew = !seat.isTold || seat.told != head.state ||
                       std::abs(seat.toldAt - head.position) > 1e-4;
    if (!isNew && !transport.isPlaying())
      return;
    if (head.state == PhPlaybackState::Stopped)
      transport.stop();
    else
      transport.cue(head.position);
    const int64_t looked = seat.lookedNs;
    seat = {};
    seat.lookedNs = looked;
    seat.told = head.state;
    seat.toldAt = head.position;
    seat.isTold = true;
    return;
  }

  seat.isTold = false;
  if (transport.loop() != head.loop)
    transport.setLoop(head.loop);
  // One that goes with the music does so here as well.
  if (transport.tempo() <= 0.0 &&
      std::abs(transport.rate() - static_cast<double>(head.rate)) > 1e-4)
    transport.setRate(head.rate);
  const double rate = std::max(static_cast<double>(head.rate), 1e-3);
  double target = head.positionAt(leaderNs);
  const bool goesRound = head.loop && lap > 0.0;
  if (!goesRound && length > 0.0 && target >= length)
    return; // It is over, or about to be.
  const bool isSettling = seat.isPlaced && hereNs - seat.placedNs < kSettleNs;
  if (isSettling)
    return;
  if (seat.isPlaced && transport.isPlaying()) {
    double off = transport.position() - target;
    if (goesRound)
      off = std::remainder(off, lap);
    const double move = seat.drift.settle(off, elapsed);
    if (!seat.drift.isFarOff()) {
      if (move != 0.0)
        transport.nudge(move);
      return;
    }
  }
  // The clock it is to start by runs once somebody asks for the output.
  double now = audio ? audio->mixTime() : 0.0;
  if (audio && now <= 0.0) {
    audio->outputDevice();
    now = audio->mixTime();
  }
  const double wait = std::max(kStartLead, -target / rate);
  target += wait * rate;
  if (goesRound && target >= range.end)
    target = range.start + std::fmod(target - range.start, lap);
  transport.playAt(now + wait, target);
  seat.isPlaced = true;
  seat.placedNs = hereNs;
  seat.drift.reset();
}

void PhShowPlaying::lead(PhScene &scene) {
  if (!_impl->group || !_impl->group->leads())
    return;
  const auto state = scene.sceneState();
  const bool plays = state != PhScene::SceneState::Stopped;
  const auto players = plays ? playersOf(scene) : std::vector<Player>();
  std::unordered_set<const PhTransport *> conducted;
  for (const Player &player : players)
    if (player.timeline && player.timeline->isPlaying())
      player.timeline->eachPlayer(
          [&](const PhTransport &one) { conducted.insert(&one); });

  PhShowScene now;
  now.key = _impl->place.key;
  now.path = _impl->place.path;
  now.state = !plays ? PhShowScene::State::Stopped
              : state == PhScene::SceneState::Running
                  ? PhShowScene::State::Running
                  : PhShowScene::State::Paused;
  now.run = plays ? _impl->run : 0;
  now.atNs = PhHostClock::now();
  now.age = _impl->age;
  now.isInFlow = _impl->place.isInFlow;
  now.heads.reserve(players.size());
  for (const Player &player : players) {
    PhShowPlayhead head;
    head.key = player.key;
    head.isConducted = conducted.contains(player.transport);
    if (player.timeline) {
      const PhTimelinePlayer::Lead lead = player.timeline->leads();
      head.state = lead.state;
      head.position = lead.time;
      head.rate = static_cast<float>(lead.speed);
      head.loop = lead.loop;
    } else {
      head.state = player.transport->playbackState();
      head.position = player.transport->position();
      head.rate = static_cast<float>(player.transport->speed());
      head.loop = player.transport->loop();
    }
    head.atNs = PhHostClock::now();
    now.heads.push_back(head);
  }
  _impl->group->publish(now);
  _impl->told = _impl->group;
  _impl->toldAs = _impl->place;
}
