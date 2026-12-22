#include "graph/nodes/music/PhNoteClipNodes.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhMusicalText.hpp"
#include "audio/PhNoteClip.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioNotes.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhNoteClipResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

namespace {

enum Setting : size_t { kLoop, kAmount, kUnit };

// The notes to play, as they happen one after the other.
struct Score {
  struct Entry {
    double quarter = 0.0;
    PhAudioEvent event; // `note` is which of the score's it is
  };
  std::vector<Entry> entries;
  double bars = 4.0; // how long it is to go round
};

std::shared_ptr<const Score> scoreOf(const PhNoteClip &clip, int track,
                                     int channel) {
  auto score = std::make_shared<Score>();
  score->bars = clip.wholeBars();
  const auto isPlayed = [&](const auto &one) {
    return (track == 0 || one.track == track - 1) &&
           (channel == 0 || one.channel == channel);
  };
  uint32_t count = 0;
  for (const PhNoteClip::Note &note : clip.notes) {
    if (!isPlayed(note))
      continue;
    PhAudioEvent event;
    event.channel = static_cast<int16_t>(note.channel);
    event.number = static_cast<int16_t>(note.number);
    event.note = ++count;
    event.value = note.velocity;
    score->entries.push_back({note.quarter, event});
    event.type = PhAudioEventType::NoteOff;
    event.value = 0.0f;
    score->entries.push_back(
        {note.quarter + std::max(1e-3, note.length), event});
  }
  for (const PhNoteClip::Change &change : clip.changes) {
    if (!isPlayed(change))
      continue;
    PhAudioEvent event;
    event.type = change.type;
    event.channel = static_cast<int16_t>(change.channel);
    event.number = static_cast<int16_t>(change.number);
    event.value = change.value;
    score->entries.push_back({change.quarter, event});
  }
  // Of what is at one place: ends, then what changes the sound, then notes.
  const auto order = [](const Score::Entry &entry) {
    return entry.event.type == PhAudioEventType::NoteOff  ? 0
           : entry.event.type == PhAudioEventType::NoteOn ? 2
                                                          : 1;
  };
  std::ranges::stable_sort(score->entries, [&](const auto &a, const auto &b) {
    return std::make_tuple(a.quarter, order(a)) <
           std::make_tuple(b.quarter, order(b));
  });
  return score;
}

class ClipProcessor : public PhAudioProcessor {
private:
  struct On {
    uint32_t index = 0; // in the score
    PhAudioEvent event;
  };
  std::shared_ptr<const Score> _score; // null: nothing to play yet
  std::array<On, 256> _on;
  size_t _count = 0;
  double _to = 0.0; // how far it has been, in the music
  uint32_t _jumps = 0;
  bool _running = false;
  bool _isAnother = false;
  double _pass = 0.0; // where the time round that is playing began
  double _start = 0.0;
  bool _loops = false;
  int _sampleRate = 48000;

  void end(int offset, PhAudioEventList &out) {
    for (size_t i = 0; i < _count; ++i) {
      PhAudioEvent event = _on[i].event;
      event.offset = offset;
      out.add(event);
    }
    _count = 0;
  }

  void play(PhAudioEvent event, int offset, PhAudioEventList &out) {
    event.offset = offset;
    if (event.type == PhAudioEventType::NoteOn) {
      if (_count == _on.size())
        return;
      const uint32_t index = event.note;
      event.note = phNextNote();
      out.add(event);
      event.type = PhAudioEventType::NoteOff;
      event.value = 0.0f;
      _on[_count++] = {index, event};
      return;
    }
    if (event.type == PhAudioEventType::NoteOff) {
      const auto last = _on.begin() + static_cast<std::ptrdiff_t>(_count);
      const auto on = std::find_if(_on.begin(), last, [&](const On &one) {
        return one.index == event.note;
      });
      if (on == last)
        return; // it began before this did
      event.note = on->event.note;
      *on = _on[--_count];
    }
    out.add(event);
  }

public:
  explicit ClipProcessor(std::shared_ptr<const Score> score)
      : _score(std::move(score)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }

  void takeOver(PhAudioProcessor &previous) override {
    const auto *from = dynamic_cast<ClipProcessor *>(&previous);
    if (!from)
      return;
    _on = from->_on;
    _count = from->_count;
    _to = from->_to;
    _jumps = from->_jumps;
    _running = from->_running;
    _start = from->_start;
    _loops = from->_loops;
    _pass = from->_pass;
    _isAnother = from->_isAnother || from->_score != _score;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const PhAudioTransport &now = block.transport;
    PhMusicalLength length;
    length.amount = phParameter(block, kAmount);
    length.unit = static_cast<PhMusicalLength::Unit>(
        static_cast<int>(phParameter(block, kUnit)));
    const double start = length.quarters(now, _sampleRate);
    const bool loops = phParameter(block, kLoop) != 0.0f;
    if (_isAnother || start != _start || loops != _loops ||
        (_running && (!now.playing || now.jumps != _jumps)))
      end(0, *out);
    _isAnother = false;
    _start = start;
    _loops = loops;
    if (!now.playing || now.perFrame <= 0.0) {
      _running = false;
      return;
    }
    if (!_running || _jumps != now.jumps)
      _to = std::max(now.start, now.quarter);
    _running = true;
    _jumps = now.jumps;
    double from = std::max(0.0, _to - start);
    _to = std::max(_to, now.quarter + now.perFrame * block.frames);
    const double to = _to - start;
    if (!_score || to <= 0.0)
      return;

    // What is a rounding error away from a block's edge is on it.
    constexpr double kHair = 1e-7;
    const auto offsetOf = [&](double quarter) {
      return std::clamp(static_cast<int>(std::lround(
                            (quarter + start - now.quarter) / now.perFrame)),
                        0, block.frames - 1);
    };
    while (from < to - kHair) {
      const double pass =
          loops ? std::floor((from + kHair) / _score->bars) * _score->bars
                : 0.0;
      // What goes on past the bar ends with it.
      if (pass != _pass)
        end(offsetOf(pass), *out);
      _pass = pass;
      const double until = loops ? std::min(to, pass + _score->bars) : to;
      const auto &entries = _score->entries;
      for (auto entry = std::lower_bound(
               entries.begin(), entries.end(), from - pass - kHair,
               [](const Score::Entry &one, double quarter) {
                 return one.quarter < quarter;
               });
           entry != entries.end() && entry->quarter < until - pass - kHair;
           ++entry)
        play(entry->event, offsetOf(pass + entry->quarter), *out);
      from = until;
    }
  }
};

// ── Recording ──────────────────────────────────────────────────────────────

// What a place in the music is written as where a frame is meant to be.
constexpr double kFine = 1 << 20;

// What was played, on its way to the file. Where it was is counted by itself,
// in quarters that go on while the music stands still.
struct Tape {
  PhAudioEventLog log;
  std::atomic<double> played{0.0};
  std::atomic<double> intoBar{0.0}; // of the music; 0 while it stands
  std::atomic<bool> isInMusic{false};
};

class RecorderProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Tape> _tape;

public:
  explicit RecorderProcessor(std::shared_ptr<Tape> tape)
      : _tape(std::move(tape)) {}

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioTransport &now = block.transport;
    const double at = _tape->played.load(std::memory_order_relaxed);
    for (const PhAudioEvent &event : block.eventsIn())
      _tape->log.add(event,
                     std::llround((at + event.offset * now.perFrame) * kFine));
    const PhAudioTransport next = now.after(block.frames);
    _tape->intoBar.store(now.playing && now.bar > 0.0 && next.quarter > 0.0
                             ? std::fmod(next.quarter, now.bar)
                             : 0.0);
    _tape->isInMusic.store(now.playing);
    _tape->played.store(at + now.perFrame * block.frames);
  }
};

PhMusicalClock *music() {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  return server ? &server->music() : nullptr;
}

} // namespace

// ── The player ─────────────────────────────────────────────────────────────

struct PhNoteClipPlayerNode::Impl {
  PhRef<PhNoteClipResource> clip;
  std::string startsAt;
  int track = 0;
  int channel = 0;
  bool leadsTempo = false;
  // The score of what is there, made again when that is another.
  mutable std::shared_ptr<const PhNoteClip> scored;
  mutable std::shared_ptr<const Score> score;
  double toldTempo = 0.0;

  std::shared_ptr<const PhNoteClip> held() const {
    const auto *resource = clip.get();
    auto notes = resource ? resource->clip() : nullptr;
    return notes && !notes->isEmpty() ? notes : nullptr;
  }
};

PhNoteClipPlayerNode::PhNoteClipPlayerNode()
    : PhSignalSettingsNode("Note Clip Player", {0.0f, 0.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addEventOutput("notes");
}

PhNoteClipPlayerNode::~PhNoteClipPlayerNode() = default;

PhRef<PhNoteClipResource> PhNoteClipPlayerNode::clip() const {
  return _impl->clip.shared();
}
void PhNoteClipPlayerNode::setClip(PhRef<PhNoteClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  notifyPropertyChanged("clip");
}

const std::string &PhNoteClipPlayerNode::startsAt() const {
  return _impl->startsAt;
}
void PhNoteClipPlayerNode::setStartsAt(const std::string &length) {
  if (_impl->startsAt == length)
    return;
  _impl->startsAt = length;
  if (length.empty()) {
    setSetting(kAmount, 0.0f, 0.0f, 0.0f, "startsAt");
  } else if (const auto read = PhMusicalLength::parse(length)) {
    setSetting(kAmount, static_cast<float>(read->amount), 0.0f, 1e5f,
               "startsAt");
    setSetting(kUnit, static_cast<float>(read->unit), 0.0f, 2.0f, "startsAt");
  }
  notifyPropertyChanged("startsAt");
}
std::string PhNoteClipPlayerNode::startsAtOptions() const {
  return "\tthe beginning\n1 bar\n2 bars\n4 bars\n8 bars\n16 bars\n32 bars";
}

int PhNoteClipPlayerNode::track() const { return _impl->track; }
void PhNoteClipPlayerNode::setTrack(int track) {
  track = std::clamp(track, 0, 0xFFFF);
  if (_impl->track == track)
    return;
  _impl->track = track;
  _impl->scored.reset();
  notifyPropertyChanged("track");
}

int PhNoteClipPlayerNode::channel() const { return _impl->channel; }
void PhNoteClipPlayerNode::setChannel(int channel) {
  channel = std::clamp(channel, 0, 16);
  if (_impl->channel == channel)
    return;
  _impl->channel = channel;
  _impl->scored.reset();
  notifyPropertyChanged("channel");
}

bool PhNoteClipPlayerNode::leadsTempo() const { return _impl->leadsTempo; }
void PhNoteClipPlayerNode::setLeadsTempo(bool leads) {
  if (_impl->leadsTempo == leads)
    return;
  _impl->leadsTempo = leads;
  _impl->toldTempo = 0.0;
  notifyPropertyChanged("leadsTempo");
}

void PhNoteClipPlayerNode::process() {
  if (!_impl->leadsTempo)
    return;
  const auto notes = _impl->held();
  auto *clock = music();
  if (!notes || !clock)
    return;
  if (_impl->toldTempo == 0.0)
    clock->setTimeSignature(notes->beatsPerBar, notes->beatUnit);
  PhAudioTransport now;
  now.bar = 4.0 * clock->beatsPerBar() / clock->beatUnit();
  now.perFrame = clock->tempo() / 60.0;
  PhMusicalLength start;
  start.amount = setting(kAmount);
  start.unit =
      static_cast<PhMusicalLength::Unit>(static_cast<int>(setting(kUnit)));
  double at = clock->position() - start.quarters(now, 1);
  if (loop() && at > 0.0)
    at = std::fmod(at, notes->wholeBars());
  // Told once: turned by hand after that, it stays so until the next change.
  if (const double tempo = notes->tempoAt(at); tempo != _impl->toldTempo) {
    _impl->toldTempo = tempo;
    clock->setTempo(tempo);
  }
}

std::unique_ptr<PhAudioProcessor>
PhNoteClipPlayerNode::createProcessor(const PhAudioProcessSetup &) const {
  if (const auto notes = _impl->held(); !notes) {
    _impl->scored.reset();
    _impl->score.reset();
  } else if (notes != _impl->scored) {
    _impl->scored = notes;
    _impl->score = scoreOf(*notes, _impl->track, _impl->channel);
  }
  return std::make_unique<ClipProcessor>(_impl->score);
}

// Another file, or that one read again, is other notes.
uint64_t PhNoteClipPlayerNode::processorSignature() const {
  const auto notes = _impl->held();
  const uint64_t held = notes ? std::bit_cast<uintptr_t>(notes.get()) : 0;
  return (held * 1099511628211ull ^ static_cast<uint64_t>(_impl->track)) *
             1099511628211ull ^
         static_cast<uint64_t>(_impl->channel);
}

// ── The recorder ───────────────────────────────────────────────────────────

struct PhNoteRecorderNode::Impl {
  std::string path = "project://notes-{}.mid";
  std::shared_ptr<Tape> tape = std::make_shared<Tape>();
  bool records = false;
  std::string file;
  PhNoteClip clip;
  std::map<uint32_t, size_t> on; // which of the clip's it is
  uint64_t place = 0;
  // Where on the tape the file begins; not known before the first note when
  // there is no music to say.
  double base = -1.0;
  uint64_t lastStart = 0;
  uint64_t lastStop = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  void start() {
    clip = {};
    on.clear();
    if (const auto *clock = music()) {
      clip.tempos.push_back({0.0, clock->tempo()});
      clip.beatsPerBar = clock->beatsPerBar();
      clip.beatUnit = clock->beatUnit();
    }
    place = tape->log.end();
    base = tape->isInMusic.load()
               ? std::max(0.0, tape->played.load() - tape->intoBar.load())
               : -1.0;
    file = PhFile::nameOfTake(path);
    records = true;
  }

  void end(size_t note, double at) {
    clip.notes[note].length = std::max(0.0, at - clip.notes[note].quarter);
  }

  void take() {
    PhAudioEvent event;
    int64_t where = 0;
    while (tape->log.read(place, event, where)) {
      const double played = static_cast<double>(where) / kFine;
      if (base < 0.0)
        base = played;
      const double at = std::max(0.0, played - base);
      switch (event.type) {
      case PhAudioEventType::NoteOn:
        on[event.note] = clip.notes.size();
        clip.notes.push_back(
            {at, 0.0, event.number, event.value, event.channel, 0});
        break;
      case PhAudioEventType::NoteOff:
        if (const auto note = on.find(event.note); note != on.end()) {
          end(note->second, at);
          on.erase(note);
        }
        break;
      case PhAudioEventType::Silence:
        for (const auto &[name, note] : on)
          end(note, at);
        on.clear();
        break;
      default:
        if (event.note == 0)
          clip.changes.push_back(
              {at, event.type, event.number, event.value, event.channel, 0});
        break;
      }
    }
  }

  bool finish() {
    take();
    records = false;
    const double at =
        base < 0.0 ? 0.0 : std::max(0.0, tape->played.load() - base);
    for (const auto &[name, note] : on)
      end(note, at);
    on.clear();
    clip.length = at;
    PhFile to(file);
    if (const auto folder = to.resolvedPath().parent_path(); !folder.empty())
      PhFile::makePath(PhFilePath::toUtf8(folder));
    return to.open(PhFile::WriteOnly) && to.write(phWriteMidiFile(clip));
  }
};

PhNoteRecorderNode::PhNoteRecorderNode()
    : PhSignalSettingsNode("Note Recorder", {}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("start");
  addExecInput("stop");
  addEventInput("notes");
  addOutput("recording", "bool");
  addOutput("count", "number");
  addOutput("file", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhNoteRecorderNode::~PhNoteRecorderNode() {
  if (_impl->records)
    _impl->finish();
}

const std::string &PhNoteRecorderNode::path() const { return _impl->path; }
void PhNoteRecorderNode::setPath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = shortened;
  notifyPropertyChanged("path");
}

bool PhNoteRecorderNode::isRecording() const { return _impl->records; }

void PhNoteRecorderNode::onStart() {
  _impl->lastStart = findInput("start")->revision();
  _impl->lastStop = findInput("stop")->revision();
}

void PhNoteRecorderNode::onStop() {
  if (_impl->records)
    _impl->finish();
}

void PhNoteRecorderNode::process() {
  const auto pulsed = [this](const char *name, uint64_t &last) {
    const uint64_t revision = findInput(name)->revision();
    if (revision == last)
      return false;
    last = revision;
    return true;
  };
  const bool stops = pulsed("stop", _impl->lastStop);
  const bool starts = pulsed("start", _impl->lastStart);
  if (_impl->records && (stops || starts)) {
    if (_impl->finish())
      findOutput("done")->setValue(++_impl->donePulse);
    else
      findOutput("failed")->setValue(++_impl->failedPulse);
  }
  if (starts)
    _impl->start();
  if (_impl->records)
    _impl->take();
  findOutput("recording")->setValue(_impl->records);
  findOutput("count")->setValue(static_cast<double>(_impl->clip.notes.size()));
  findOutput("file")->setValue(PhVariant(_impl->file));
}

std::unique_ptr<PhAudioProcessor>
PhNoteRecorderNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<RecorderProcessor>(_impl->tape);
}

PH_REGISTRATION {
  PhType<PhNoteClipPlayerNode>("NoteClipPlayerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays the notes of a MIDI file, in time with the musical "
                "clock.")
      .method("startsAtOptions", &PhNoteClipPlayerNode::startsAtOptions)
      .property("clip", &PhNoteClipPlayerNode::clip,
                &PhNoteClipPlayerNode::setClip)
      .meta(PhMeta::Description, "The MIDI File asset.")
      .property("loop", &PhNoteClipPlayerNode::loop,
                &PhNoteClipPlayerNode::setLoop)
      .meta(PhMeta::Description, "Round and round, in whole bars.")
      .property("startsAt", &PhNoteClipPlayerNode::startsAt,
                &PhNoteClipPlayerNode::setStartsAt)
      .meta(PhMeta::OptionsMethod, "startsAtOptions")
      .meta(PhMeta::Description,
            "How far into the music it begins: 8 bars. Empty is the "
            "beginning.")
      .property("track", &PhNoteClipPlayerNode::track,
                &PhNoteClipPlayerNode::setTrack)
      .meta(PhMeta::Description,
            "Only this track of the file, counted from 1. 0 is all.")
      .meta(PhMeta::Min, 0)
      .property("channel", &PhNoteClipPlayerNode::channel,
                &PhNoteClipPlayerNode::setChannel)
      .meta(PhMeta::Description, "Only this channel, 1 to 16. 0 is all.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 16)
      .property("leadsTempo", &PhNoteClipPlayerNode::leadsTempo,
                &PhNoteClipPlayerNode::setLeadsTempo)
      .meta(PhMeta::Description,
            "The music takes on the file's tempo and time signature.");

  PhType<PhNoteRecorderNode>("NoteRecorderNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Writes what is played to a MIDI file, from start to stop.")
      .property("path", &PhNoteRecorderNode::path, &PhNoteRecorderNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "MIDI (*.mid)")
      .meta(PhMeta::Description,
            "The file. One of that name is replaced; {} in it is the date and "
            "time it was started at, which keeps every take.")
      .readOnlyProperty("isRecording", &PhNoteRecorderNode::isRecording)
      .meta(PhMeta::Description, "Whether it is recording now.");
}
