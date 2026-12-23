#include "graph/nodes/music/PhScoreFollowerNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhScoreFollower.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioNotes.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhNoteClipResource.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace {

// How far past a note that does not come the music goes before it waits.
constexpr double kPatience = 0.5; // quarters

struct Ear {
  PhAudioEventLog log;
  std::atomic<int> sampleRate{48000};
};

class HearingProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Ear> _ear;

public:
  explicit HearingProcessor(std::shared_ptr<Ear> ear) : _ear(std::move(ear)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _ear->sampleRate.store(std::max(1, setup.sampleRate));
  }
  void process(const PhAudioProcessBlock &block) override {
    for (const PhAudioEvent &event : block.eventsIn())
      if (event.type == PhAudioEventType::NoteOn)
        _ear->log.add(event, block.transport.frame + event.offset);
  }
};

PhAudioServer *mix() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

} // namespace

struct PhScoreFollowerNode::Impl {
  std::shared_ptr<Ear> ear = std::make_shared<Ear>();
  uint64_t place = 0;
  PhRef<PhNoteClipResource> clip;
  int track = 0;
  bool leads = false;

  PhScoreFollower follower;
  std::shared_ptr<const PhNoteClip> score; // that the follower has
  uint64_t lastRestart = 0;
  uint64_t matched = 0;
  uint64_t done = 0; // the last note was played

  // What it does with the music.
  enum class Leading { No, Goes, Waits };
  Leading leading = Leading::No;
  bool started = false; // it was still before this led it

  void take() {
    const auto *resource = clip.get();
    auto notes = resource ? resource->clip() : nullptr;
    if (notes == score)
      return;
    score = std::move(notes);
    std::vector<PhNoteClip::Note> played;
    if (score)
      for (const PhNoteClip::Note &note : score->notes)
        if (track == 0 || note.track == track - 1)
          played.push_back(note);
    follower.setNotes(played, score ? score->tempoAt(0.0) : 0.0);
    leading = Leading::No;
  }

  // The music, a frame of the picture further.
  void lead(PhMusicalClock &clock, double now, bool heard) {
    if (heard) {
      started = started || !clock.isPlaying();
      leading = Leading::Goes;
    } else if (leading != Leading::Goes) {
      return;
    } else if (!clock.isPlaying()) { // somebody else stopped it
      leading = Leading::No;
      return;
    }
    const double at = follower.quarterAt(now);
    const auto next = follower.next();
    if (next && at > *next + kPatience) {
      clock.stop();
      leading = Leading::Waits;
      return;
    }
    clock.follow(at, now, follower.tempo());
    if (!next) { // it goes on by itself
      clock.setTempo(follower.tempo());
      leading = Leading::No;
    }
  }
};

PhScoreFollowerNode::PhScoreFollowerNode()
    : PhSignalSettingsNode("Score Follower", {}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addEventInput("notes");
  addExecInput("restart");
  addExecOutput("matched");
  addExecOutput("done");
  addOutput("position", "number");
  addOutput("bar", "number");
  addOutput("progress", "number");
  addOutput("tempo", "number");
}

PhScoreFollowerNode::~PhScoreFollowerNode() = default;

PhRef<PhNoteClipResource> PhScoreFollowerNode::clip() const {
  return _impl->clip.shared();
}
void PhScoreFollowerNode::setClip(PhRef<PhNoteClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  notifyPropertyChanged("clip");
}

int PhScoreFollowerNode::track() const { return _impl->track; }
void PhScoreFollowerNode::setTrack(int track) {
  track = std::clamp(track, 0, 0xFFFF);
  if (_impl->track == track)
    return;
  _impl->track = track;
  _impl->score.reset();
  notifyPropertyChanged("track");
}

bool PhScoreFollowerNode::leads() const { return _impl->leads; }
void PhScoreFollowerNode::setLeads(bool leads) {
  if (_impl->leads == leads)
    return;
  _impl->leads = leads;
  _impl->leading = Impl::Leading::No;
  notifyPropertyChanged("leads");
}

void PhScoreFollowerNode::onStart() {
  _impl->place = _impl->ear->log.end();
  _impl->lastRestart = findInput("restart")->revision();
  _impl->follower.restart();
  _impl->leading = Impl::Leading::No;
  _impl->started = false;
}

void PhScoreFollowerNode::onStop() {
  if (auto *server = mix(); server && _impl->started)
    server->music().stop();
  _impl->leading = Impl::Leading::No;
  _impl->started = false;
}

void PhScoreFollowerNode::process() {
  Impl &impl = *_impl;
  impl.take();
  PhScoreFollower &follower = impl.follower;
  if (const uint64_t revision = findInput("restart")->revision();
      revision != impl.lastRestart) {
    impl.lastRestart = revision;
    impl.place = impl.ear->log.end();
    impl.leading = Impl::Leading::No;
    follower.restart();
  }

  PhAudioEvent event;
  int64_t frame = 0;
  bool heard = false;
  while (impl.ear->log.read(impl.place, event, frame)) {
    if (!follower.hear(event.number, static_cast<double>(frame) /
                                         impl.ear->sampleRate.load()))
      continue;
    heard = true;
    findOutput("matched")->setValue(++impl.matched);
    if (follower.isAtEnd())
      findOutput("done")->setValue(++impl.done);
  }

  auto *server = mix();
  if (server && impl.leads)
    impl.lead(server->music(), server->mixTime(), heard);
  // It goes on between two notes, and not past the one that is to come.
  double at = follower.quarter();
  if (server && follower.hasBegun())
    if (const auto next = follower.next())
      at = std::clamp(follower.quarterAt(server->mixTime()), at, *next);
  const double bar =
      impl.score ? 4.0 * impl.score->beatsPerBar / impl.score->beatUnit : 4.0;
  const double length = impl.score ? impl.score->length : 0.0;
  findOutput("position")->setValue(at);
  findOutput("bar")->setValue(std::floor(at / bar + 1e-9) + 1.0);
  findOutput("progress")
      ->setValue(length > 0.0 ? std::clamp(at / length, 0.0, 1.0) : 0.0);
  findOutput("tempo")->setValue(follower.tempo());
}

std::unique_ptr<PhAudioProcessor>
PhScoreFollowerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<HearingProcessor>(_impl->ear);
}

PH_REGISTRATION {
  PhType<PhScoreFollowerNode>("ScoreFollowerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Listens to somebody who plays a piece, and says where in it "
                "they are: in quarter notes, by the bar, and with a pulse at "
                "each place. Wrong notes and notes left out are forgiven.")
      .property("clip", &PhScoreFollowerNode::clip,
                &PhScoreFollowerNode::setClip)
      .meta(PhMeta::Description,
            "The piece, as a MIDI File asset: the notes they are to play.")
      .property("track", &PhScoreFollowerNode::track,
                &PhScoreFollowerNode::setTrack)
      .meta(PhMeta::Description,
            "Only this track of it, counted from 1. 0 is all.")
      .meta(PhMeta::Min, 0)
      .property("leads", &PhScoreFollowerNode::leads,
                &PhScoreFollowerNode::setLeads)
      .meta(PhMeta::Description,
            "The music goes along with whoever plays, and waits for them: a "
            "Note Clip Player on another track of the same file accompanies "
            "them.");
}
