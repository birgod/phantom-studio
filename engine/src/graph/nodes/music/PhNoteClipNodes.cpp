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
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {

enum Setting : size_t { kLoop, kAmount, kUnit };

// The notes to play, as they happen one after the other.
struct Score {
  struct Entry {
    double quarter = 0.0;
    PhAudioEvent event; // `note` is which of the score's it is
    float chance = 1.0f;
    float range = 0.0f;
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
    score->entries.push_back(
        {note.quarter, event, note.chance, note.velocityRange});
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

// From 0 to 1, for one thing of one note in one time round: the same on every
// machine of a show, and each time the music comes by there.
double luck(int64_t round, uint32_t note, uint32_t what) {
  uint64_t x = static_cast<uint64_t>(round) * 0x9e3779b97f4a7c15ull ^
               (static_cast<uint64_t>(note) << 2 | what);
  x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ x >> 27) * 0x94d049bb133111ebull;
  return static_cast<double>((x ^ x >> 31) >> 11) * 0x1p-53;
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
           ++entry) {
        PhAudioEvent event = entry->event;
        if (event.type == PhAudioEventType::NoteOn) {
          const auto round = std::llround(pass / _score->bars);
          if (entry->chance < 1.0f &&
              luck(round, event.note, 0) >= entry->chance)
            continue;
          if (entry->range != 0.0f)
            event.value = std::clamp(
                event.value + entry->range * static_cast<float>(
                                                 luck(round, event.note, 1)),
                0.01f, 1.0f);
        }
        play(event, offsetOf(pass + entry->quarter), *out);
      }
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
  std::atomic<double> seconds{0.0}; // of sound, the same way
  // Where the bar of the music that is played begins there, which may be
  // before it began itself; not a number while the music stands.
  std::atomic<double> line{std::numeric_limits<double>::quiet_NaN()};
};

class RecorderProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Tape> _tape;
  double _sampleRate;

public:
  RecorderProcessor(std::shared_ptr<Tape> tape, int sampleRate)
      : _tape(std::move(tape)), _sampleRate(sampleRate) {}

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioTransport &now = block.transport;
    const double at = _tape->played.load(std::memory_order_relaxed);
    for (const PhAudioEvent &event : block.eventsIn())
      _tape->log.add(event,
                     std::llround((at + event.offset * now.perFrame) * kFine));
    const PhAudioTransport next = now.after(block.frames);
    const double played = at + now.perFrame * block.frames;
    const double intoBar = now.bar > 0.0 && next.quarter > 0.0
                               ? std::fmod(next.quarter, now.bar)
                               : 0.0;
    _tape->line.store(now.playing ? played - intoBar
                                  : std::numeric_limits<double>::quiet_NaN());
    _tape->seconds.store(_tape->seconds.load(std::memory_order_relaxed) +
                         block.frames / _sampleRate);
    _tape->played.store(played);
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

namespace {

// Of what was played, in the order it was, a clip.
struct Take {
  PhNoteClip clip;
  std::map<uint32_t, size_t> on; // which of the clip's it is

  Take() {
    if (const auto *clock = music()) {
      clip.tempos.push_back({0.0, clock->tempo()});
      clip.beatsPerBar = clock->beatsPerBar();
      clip.beatUnit = clock->beatUnit();
    }
  }

  void end(size_t note, double at) {
    clip.notes[note].length = std::max(0.0, at - clip.notes[note].quarter);
  }
  void endAll(double at) {
    for (const auto &[name, note] : on)
      end(note, at);
    on.clear();
  }

  void add(const PhAudioEvent &event, double at) {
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
      endAll(at);
      break;
    default:
      if (event.note == 0)
        clip.changes.push_back(
            {at, event.type, event.number, event.value, event.channel, 0});
      break;
    }
  }

  bool write(const std::string &path) const {
    PhFile to(path);
    if (const auto folder = to.resolvedPath().parent_path(); !folder.empty())
      PhFile::makePath(PhFilePath::toUtf8(folder));
    return to.open(PhFile::WriteOnly) && to.write(phWriteMidiFile(clip));
  }
};

constexpr double kNowhere = std::numeric_limits<double>::quiet_NaN();

// What was played lately, for whoever wants it after all.
class Memory {
private:
  // More than are played by hand; a sensor on a knob all day is cut short.
  static constexpr size_t kMost = 1 << 18;

  struct Played {
    PhAudioEvent event;
    double at = 0.0;       // on the tape, in quarters
    double bar = kNowhere; // where the bar it is in begins there, with music
    double when = 0.0;     // in seconds of sound

    bool isNote() const {
      return event.type == PhAudioEventType::NoteOn ||
             event.type == PhAudioEventType::NoteOff ||
             event.type == PhAudioEventType::Silence;
    }
  };
  std::deque<Played> _played;
  std::vector<PhNoteClip::Tempo> _tempos; // on the tape as well

public:
  void clear() {
    _played.clear();
    _tempos.clear();
  }

  // `line`: where on the tape a bar of the music begins, `bar` quarters long;
  // kNowhere while the music stands.
  void add(const PhAudioEvent &event, double at, double line, double bar,
           double when) {
    const double begins =
        bar > 0.0 ? line + std::floor((at - line) / bar + 1e-5) * bar
                  : kNowhere;
    _played.push_back({event, at, begins, when});
    if (_played.size() > kMost)
      _played.pop_front();
  }
  void setTempo(double at, double tempo) {
    if (_tempos.empty() || _tempos.back().tempo != tempo)
      _tempos.push_back({at, tempo});
  }
  void forget(double before) {
    while (!_played.empty() && _played.front().when < before)
      _played.pop_front();
    // The one that holds as the first begins stays.
    const double first = _played.empty() ? std::numeric_limits<double>::max()
                                         : _played.front().at;
    size_t past = 0;
    while (past + 1 < _tempos.size() && _tempos[past + 1].quarter <= first)
      ++past;
    _tempos.erase(_tempos.begin(),
                  _tempos.begin() + static_cast<std::ptrdiff_t>(past));
  }

  // Nothing when no note is in it. `now` is on the tape.
  std::optional<Take> take(double now) const {
    // Back to where nothing was heard for long: a note that is held is.
    size_t first = _played.size();
    double heard = 0.0; // when a note last was
    std::set<uint32_t> held;
    for (size_t i = 0; i < _played.size(); ++i) {
      if (!_played[i].isNote())
        continue;
      const PhAudioEvent &event = _played[i].event;
      if (event.type == PhAudioEventType::NoteOn) {
        if (first == _played.size() ||
            (held.empty() &&
             _played[i].when - heard > PhNoteRecorderNode::kRest))
          first = i;
        held.insert(event.note);
      } else if (event.type == PhAudioEventType::NoteOff) {
        held.erase(event.note);
      } else {
        held.clear();
      }
      heard = _played[i].when;
    }
    if (first == _played.size())
      return std::nullopt;

    const double base =
        std::isnan(_played[first].bar) ? _played[first].at : _played[first].bar;
    Take made;
    // How the pedal and the wheels stood as it began.
    std::map<std::tuple<int, int, int>, PhAudioEvent> stood;
    for (size_t i = 0; i < first; ++i)
      if (const PhAudioEvent &event = _played[i].event; !_played[i].isNote())
        stood[{static_cast<int>(event.type), event.number, event.channel}] =
            event;
    for (const auto &[what, event] : stood)
      made.add(event, 0.0);
    double end = base;
    for (size_t i = first; i < _played.size(); ++i) {
      // A knob that was turned long after the last note is no part of it.
      if (held.empty() && _played[i].when - heard > PhNoteRecorderNode::kRest)
        break;
      made.add(_played[i].event, _played[i].at - base);
      end = _played[i].at;
    }
    if (!made.on.empty())
      end = std::max(end, now);
    made.endAll(end - base);
    made.clip.length = end - base;
    std::vector<PhNoteClip::Tempo> tempos;
    for (const PhNoteClip::Tempo &one : _tempos) {
      if (one.quarter <= base)
        tempos.clear();
      if (one.quarter <= end)
        tempos.push_back({std::max(0.0, one.quarter - base), one.tempo});
    }
    if (!tempos.empty())
      made.clip.tempos = std::move(tempos);
    return made;
  }
};

} // namespace

struct PhNoteRecorderNode::Impl {
  std::string path = "project://notes-{}.mid";
  std::shared_ptr<Tape> tape = std::make_shared<Tape>();
  double keeps = 300.0;
  Memory memory;
  std::optional<Take> take; // while it records
  std::string file;
  size_t count = 0;
  uint64_t place = 0;
  // Where on the tape the file begins; not known before the first note when
  // there is no music to say.
  double base = kNowhere;
  uint64_t lastStart = 0;
  uint64_t lastStop = 0;
  uint64_t lastCapture = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  void start() {
    take.emplace();
    base = tape->line.load();
    file = PhFile::nameOfTake(path);
  }

  // What was played since it last looked.
  void listen() {
    PhAudioEvent event;
    int64_t where = 0;
    const double now = tape->seconds.load();
    const double line = tape->line.load();
    const auto *clock = music();
    const double length =
        clock ? 4.0 * clock->beatsPerBar() / clock->beatUnit() : 4.0;
    if (keeps > 0.0 && clock)
      memory.setTempo(tape->played.load(), clock->tempo());
    while (tape->log.read(place, event, where)) {
      const double played = static_cast<double>(where) / kFine;
      if (keeps > 0.0)
        memory.add(event, played, line, length, now);
      if (!take)
        continue;
      if (std::isnan(base))
        base = played;
      take->add(event, std::max(0.0, played - base));
    }
    memory.forget(now - keeps);
    if (take)
      count = take->clip.notes.size();
  }

  bool finish() {
    listen();
    Take made = *std::exchange(take, std::nullopt);
    const double at =
        std::isnan(base) ? 0.0 : std::max(0.0, tape->played.load() - base);
    made.endAll(at);
    made.clip.length = at;
    return made.write(file);
  }

  bool capture() {
    const auto made = memory.take(tape->played.load());
    if (!made)
      return false;
    const std::string to = PhFile::nameOfTake(path);
    // Not over the one that is being recorded.
    if (take && to == file)
      return false;
    if (!made->write(to))
      return false;
    if (!take) {
      file = to;
      count = made->clip.notes.size();
    }
    return true;
  }
};

PhNoteRecorderNode::PhNoteRecorderNode()
    : PhSignalSettingsNode("Note Recorder", {}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("start");
  addExecInput("stop");
  addExecInput("capture");
  addEventInput("notes");
  addOutput("recording", "bool");
  addOutput("count", "number");
  addOutput("file", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhNoteRecorderNode::~PhNoteRecorderNode() {
  if (_impl->take)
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

bool PhNoteRecorderNode::isRecording() const { return _impl->take.has_value(); }

double PhNoteRecorderNode::keeps() const { return _impl->keeps; }
void PhNoteRecorderNode::setKeeps(double seconds) {
  seconds = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 3600.0) : 0.0;
  if (_impl->keeps == seconds)
    return;
  _impl->keeps = seconds;
  if (seconds == 0.0)
    _impl->memory.clear();
  notifyPropertyChanged("keeps");
}

void PhNoteRecorderNode::onStart() {
  _impl->lastStart = findInput("start")->revision();
  _impl->lastStop = findInput("stop")->revision();
  _impl->lastCapture = findInput("capture")->revision();
  // Of this run only.
  _impl->memory.clear();
  _impl->place = _impl->tape->log.end();
}

void PhNoteRecorderNode::onStop() {
  if (_impl->take)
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
  const auto say = [this](bool good) {
    if (good)
      findOutput("done")->setValue(++_impl->donePulse);
    else
      findOutput("failed")->setValue(++_impl->failedPulse);
  };
  const bool stops = pulsed("stop", _impl->lastStop);
  const bool starts = pulsed("start", _impl->lastStart);
  const bool captures = pulsed("capture", _impl->lastCapture);
  // What came before `start` is no part of what it starts.
  _impl->listen();
  if (_impl->take && (stops || starts))
    say(_impl->finish());
  if (captures)
    say(_impl->capture());
  if (starts)
    _impl->start();
  findOutput("recording")->setValue(_impl->take.has_value());
  findOutput("count")->setValue(static_cast<double>(_impl->count));
  findOutput("file")->setValue(PhVariant(_impl->file));
}

std::unique_ptr<PhAudioProcessor>
PhNoteRecorderNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return std::make_unique<RecorderProcessor>(_impl->tape, setup.sampleRate);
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
                "Writes what is played to a MIDI file, from start to stop. "
                "Capture writes what was played just before, though nobody had "
                "started it.")
      .property("path", &PhNoteRecorderNode::path, &PhNoteRecorderNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "MIDI (*.mid)")
      .meta(PhMeta::Description,
            "The file. One of that name is replaced; {} in it is the date and "
            "time it was started at, which keeps every take.")
      .property("keeps", &PhNoteRecorderNode::keeps,
                &PhNoteRecorderNode::setKeeps)
      .meta(PhMeta::Description,
            "How far back capture goes at most. It writes what was played "
            "since nothing was heard for 20 seconds, from the beginning of a "
            "bar. 0 remembers nothing.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 10.0)
      .readOnlyProperty("isRecording", &PhNoteRecorderNode::isRecording)
      .meta(PhMeta::Description, "Whether it is recording now.");
}
