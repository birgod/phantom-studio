#include "audio/dsp/PhAudioLooper.hpp"

#include "audio/dsp/PhAudioMath.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using State = PhAudioLooperState;

constexpr double kFade = 0.005; // seconds, of whatever begins or ends
// A pedal is pressed on the beat or a little after it. So long after, the beat
// that was is meant and not the next.
constexpr double kLate = 0.2;
// So many frames are copied to the next take in a block.
constexpr int64_t kCopied = 8192;

float numberOf(float value) { return std::isfinite(value) ? value : 0.0f; }

} // namespace

void PhAudioLooperLink::tell(PhAudioLooperCommand command) {
  const uint64_t at = _told.load(std::memory_order_relaxed);
  _commands[at % kHeld].store(static_cast<uint8_t>(command),
                              std::memory_order_relaxed);
  _told.store(at + 1, std::memory_order_release);
}

PhAudioLooperCommand PhAudioLooperLink::next(uint64_t &seen) const {
  if (const uint64_t all = told(); all - seen > kHeld)
    seen = all - kHeld;
  return static_cast<PhAudioLooperCommand>(
      _commands[seen++ % kHeld].load(std::memory_order_relaxed));
}

bool PhAudioLooperLink::speaks(const void *looper) {
  const void *speaker = nullptr;
  return _speaker.compare_exchange_strong(speaker, looper,
                                          std::memory_order_acq_rel) ||
         speaker == looper;
}

void PhAudioLooperLink::isGone(const void *looper) {
  _speaker.compare_exchange_strong(looper, nullptr, std::memory_order_acq_rel);
}

// Frames are counted from when it was made. A moment on the clock falls
// between two of them, so where the loop began and how long it is are not whole
// numbers: each pass begins at the frame nearest to where it should, and the
// loop stays with the clock for as long as that keeps its tempo.
struct PhAudioLooper::Tape {
  // ── What it is made for ─────────────────────────────────────────────────
  int channels = 0;
  int sampleRate = 48000;
  int64_t room = 0; // the longest loop
  int64_t held = 0; // and what a take has, with what came in after its end
  int64_t fade = 1;
  int64_t late = 0;
  std::vector<std::vector<float>> takes; // a channel after the other
  std::vector<float> past;               // what came in last, round
  int64_t pastFrames = 0;

  // ── The loop ────────────────────────────────────────────────────────────
  uint64_t seen = 0; // of what it was told
  bool pedalDown = false;
  int64_t now = 0;
  State state = State::Empty;
  bool clearing = false; // once it is silent
  double begins = 0.0;   // the first recording
  double lasts = 0.0;    // 0 until that is over
  int64_t size = 0;      // the places in it
  int64_t later = 0;

  enum class Due { Nothing, Recording, Playing, Overdubbing };
  Due due = Due::Nothing; // at the next beat
  bool closing = false;   // was told to end
  bool playsThen = false;
  bool isTimed = false; // it began on the clock
  double quarters = 0.0;

  // ── Playing ─────────────────────────────────────────────────────────────
  double pass = 0.0; // when this one began
  bool plays = false;
  float gain = 0.0f;
  int current = 0; // the take
  int before = 0;  // the one heard until a moment ago
  float swap = 0.0f;
  int undos = 0;
  int redos = 0;
  uint64_t passes = 0;

  // ── The next take, which begins as this one is ──────────────────────────
  int copyFrom = 0;
  int copyTo = 0;
  int64_t copyStart = 0;
  int64_t copied = 0; // from there on; all of it once it is `size`

  // ── Recording ───────────────────────────────────────────────────────────
  // By what was played when it was: `later` frames ago.
  struct Turn {
    int64_t at = 0;
    bool on = false;
    double pass = 0.0;
    int take = 0;
  };
  std::array<Turn, 64> turns{};
  size_t firstTurn = 0;
  size_t turnCount = 0;
  bool writes = false;
  bool isFirst = false; // there is nothing under it
  bool isOpen = false;  // and it has no end yet
  float level = 0.0f;
  int target = 0;
  double writePass = 0.0;

  void clear() {
    state = State::Empty;
    clearing = closing = plays = writes = isFirst = isOpen = false;
    due = Due::Nothing;
    lasts = 0.0;
    size = 0;
    gain = swap = level = 0.0f;
    current = before = target = 0;
    undos = redos = 0;
    copied = 0;
    firstTurn = turnCount = 0;
  }

  static int64_t frameOf(double moment) { return std::llround(moment); }

  float *take(int index, int channel) {
    return takes[static_cast<size_t>(index)].data() + channel * held;
  }
  bool isCopying() const { return size > 0 && copied < size; }
  int64_t sinceCopy(int64_t place) const {
    return place >= copyStart ? place - copyStart : place - copyStart + size;
  }
  void copyUpTo(int64_t frames) {
    frames = std::min(frames, size);
    while (copied < frames) {
      const int64_t from = (copyStart + copied) % size;
      const int64_t count = std::min(frames - copied, size - from);
      for (int c = 0; c < channels; ++c)
        std::copy_n(take(copyFrom, c) + from, count, take(copyTo, c) + from);
      copied += count;
    }
  }
  // Where a take has what is at a place, which may not be copied yet.
  int holderOf(int index, int64_t place) const {
    return index == copyTo && isCopying() && sinceCopy(place) >= copied
               ? copyFrom
               : index;
  }

  // On to the pass that `moment` is in. True for another than before.
  bool advance(double &from, int64_t moment) const {
    bool another = false;
    while (moment >= frameOf(from + lasts)) {
      from += lasts;
      another = true;
    }
    return another;
  }
  int64_t placeAt(double from, int64_t moment) const {
    return std::clamp<int64_t>(moment - frameOf(from), 0, size - 1);
  }

  // ── The clock ───────────────────────────────────────────────────────────
  struct Clock {
    bool counts = false;   // it runs, and beats are waited for
    double since = 0.0;    // frames since the last one
    bool isMeant = false;  // that one, and not the next
    double perFrame = 0.0; // quarters
    double bar = 4.0;
  };

  void turn(int64_t at, bool on, double from) {
    if (turnCount == turns.size())
      return; // more than anybody can press
    turns[(firstTurn + turnCount++) % turns.size()] = {at, on, from, current};
  }

  void beginRecording(double moment, const Clock &clock) {
    state = State::Recording;
    due = Due::Nothing;
    closing = false;
    begins = moment;
    isTimed = clock.counts;
    // As of the frame before, as watchEnd() goes on by one.
    quarters = (static_cast<double>(now) - moment - 1.0) * clock.perFrame;
    turn(frameOf(moment), true, moment);
    isFirst = isOpen = true;
  }
  void beginPlaying(double moment, bool over) {
    due = Due::Nothing;
    pass = moment;
    plays = true;
    ++passes;
    state = State::Playing;
    if (over)
      beginOver();
  }
  void beginOver() {
    state = State::Overdubbing;
    advance(pass, now);
    const bool goesOn = isCopying() && current == copyTo;
    // Pressed again before the take there is was even copied: it is the same
    // layer, and one step back takes both.
    if (takes.size() > 1 && !goesOn) {
      copyFrom = current;
      copyTo = (current + 1) % static_cast<int>(takes.size());
      copyStart = placeAt(pass, now);
      copied = 0;
      // The same sound still: nothing to go over from.
      current = copyTo;
      undos = std::min(undos + 1, static_cast<int>(takes.size()) - 1);
      redos = 0;
    }
    turn(now, true, pass);
  }
  void endOver() {
    turn(now, false, pass);
    state = State::Playing;
  }

  void close(double moment) {
    lasts = moment - begins;
    size = static_cast<int64_t>(std::ceil(lasts - 1e-6));
    copied = size;
    copyStart = 0;
    closing = false;
    turn(frameOf(moment), false, moment);
    if (playsThen) {
      beginPlaying(moment, false);
      advance(pass, now);
    } else {
      state = State::Stopped;
    }
  }
  // Whether the first recording ends here.
  void watchEnd(const Clock &clock, double bars) {
    const auto moment = static_cast<double>(now);
    const double least = static_cast<double>(later + 2 * fade);
    const double last = moment - clock.since;
    quarters += clock.perFrame;
    if (closing) {
      if (!clock.counts || !isTimed) {
        if (moment - begins >= least)
          close(moment);
      } else if (clock.since < 1.0 && last - begins >= least) {
        close(last);
      }
    } else if (const double all = bars * clock.bar;
               isTimed && clock.counts && all > 0.0 && quarters >= all) {
      playsThen = true;
      close(
          std::max(begins + least, moment - (quarters - all) / clock.perFrame));
    }
    // There is no more room. On the clock it is as long as fits.
    if (state == State::Recording && now - frameOf(begins) >= room) {
      playsThen = playsThen || !closing;
      close(isTimed && clock.counts && last - begins >= least
                ? last
                : begins + static_cast<double>(room));
    }
  }

  void press(PhAudioLooperCommand command, const Clock &clock) {
    using Command = PhAudioLooperCommand;
    const auto moment = static_cast<double>(now);
    // What begins does so on the beat, now or at the next one.
    const auto begin = [&](Due what) {
      if (clock.counts && !clock.isMeant) {
        due = what;
        state = State::Waiting;
        return;
      }
      const double at = clock.counts ? moment - clock.since : moment;
      if (what == Due::Recording)
        beginRecording(at, clock);
      else
        beginPlaying(at, what == Due::Overdubbing);
    };
    const auto end = [&](bool playing) {
      playsThen = playing;
      if (closing)
        return;
      const double last = moment - clock.since;
      if (isTimed && clock.counts && clock.isMeant &&
          last - begins >= static_cast<double>(later + 2 * fade))
        close(last);
      else
        closing = true; // which watchEnd() looks at in this same frame
    };

    switch (command) {
    case Command::Record:
      if (state == State::Empty)
        begin(Due::Recording);
      else if (state == State::Waiting)
        rest();
      else if (state == State::Recording)
        end(true);
      else if (state == State::Playing)
        beginOver();
      else if (state == State::Overdubbing)
        endOver();
      else
        begin(Due::Overdubbing);
      break;
    case Command::Play:
      if (state == State::Recording)
        end(true);
      else if (state == State::Overdubbing)
        endOver();
      else if (state == State::Stopped)
        begin(Due::Playing);
      break;
    case Command::Stop:
      if (state == State::Recording) {
        end(false);
      } else if (state != State::Empty) {
        if (state == State::Overdubbing)
          endOver();
        rest();
      }
      break;
    case Command::Undo:
    case Command::Redo: {
      if (state == State::Overdubbing)
        endOver();
      const bool back = command == Command::Undo;
      int &from = back ? undos : redos;
      if (from == 0)
        break;
      --from;
      ++(back ? redos : undos);
      const int count = static_cast<int>(takes.size());
      before = current;
      swap = 1.0f;
      current = (current + (back ? count - 1 : 1)) % count;
      break;
    }
    case Command::Clear:
      clearing = true;
      state = State::Empty;
      plays = writes = isOpen = closing = false;
      due = Due::Nothing;
      level = 0.0f;
      firstTurn = turnCount = 0;
      break;
    }
  }
  void rest() {
    due = Due::Nothing;
    plays = false;
    state = size > 0 ? State::Stopped : State::Empty;
  }

  // ── A frame ─────────────────────────────────────────────────────────────

  float heard(int64_t moment, int channel) const {
    return past[static_cast<size_t>((moment % pastFrames) * channels +
                                    channel)];
  }

  // The first recording has come to its end: from here on it is a loop, and
  // what was recorded past the end while nobody knew is its beginning too.
  void bend(int64_t moment) {
    const int64_t length = frameOf(begins + lasts) - frameOf(begins);
    const int64_t past = moment - (frameOf(begins) + length);
    for (int c = 0; c < channels; ++c) {
      float *samples = take(target, c);
      for (int64_t k = 0; k < std::min({past, fade, size}); ++k)
        samples[k] += samples[length + k] *
                      (1.0f - static_cast<float>(k + 1) / float(fade));
      if (past == 0 && size > length)
        samples[length] = heard(now, c) * level;
    }
    isOpen = false;
    writePass = begins + lasts;
  }

  void write(float keep) {
    const int64_t moment = now - later;
    if (isOpen && lasts > 0.0 && moment >= frameOf(begins + lasts))
      bend(moment);
    while (turnCount > 0 && turns[firstTurn].at <= moment) {
      const Turn each = turns[firstTurn];
      firstTurn = (firstTurn + 1) % turns.size();
      --turnCount;
      const int64_t since = moment - each.at;
      writes = each.on;
      if (each.on) {
        isFirst = lasts == 0.0 || isOpen;
        writePass = each.pass;
        target = each.take;
        if (isFirst) {
          // It began a little before anybody said so.
          for (int64_t k = 0; k < std::min(since, held); ++k)
            for (int c = 0; c < channels; ++c)
              take(target, c)[k] =
                  heard(now - since + k, c) *
                  std::min(1.0f, static_cast<float>(k + 1) / float(fade));
          level = std::min(1.0f, static_cast<float>(since) / float(fade));
        }
      } else {
        level = std::max(0.0f, level - static_cast<float>(since) / float(fade));
      }
    }
    const float step = 1.0f / static_cast<float>(fade);
    level =
        writes ? std::min(1.0f, level + step) : std::max(0.0f, level - step);
    if (level <= 0.0f)
      return;

    if (isOpen) {
      if (const int64_t place = moment - frameOf(begins);
          place >= 0 && place < held)
        for (int c = 0; c < channels; ++c)
          take(target, c)[place] = heard(now, c) * level;
      return;
    }
    const double old = writePass;
    const bool another = advance(writePass, moment);
    const int64_t place = placeAt(writePass, moment);
    const auto add = [&](int64_t at) {
      int into = target;
      if (into == copyTo && isCopying()) {
        const int64_t since = sinceCopy(at);
        if (since < copied + kCopied)
          copyUpTo(since + 1);
        else
          into = copyFrom; // from where it will be copied
      }
      // What goes on past the end of the first one takes nothing from it.
      const float stays = isFirst ? 1.0f : 1.0f - level * (1.0f - keep);
      for (int c = 0; c < channels; ++c) {
        float &sample = take(into, c)[at];
        sample = sample * stays + heard(now, c) * level;
      }
    };
    // A pass that was a frame shorter than there are places.
    if (another && frameOf(old + lasts) - frameOf(old) < size)
      add(size - 1);
    add(place);
  }

  // How far it is, 0 to 1. The sound is added to `out`.
  float play(float *const *out, int outputs, int frame) {
    if (!plays && gain <= 0.0f)
      return 0.0f;
    if (advance(pass, now) && plays)
      ++passes;
    const int64_t place = placeAt(pass, now);
    const float step = 1.0f / static_cast<float>(fade);
    gain = plays ? std::min(1.0f, gain + step) : std::max(0.0f, gain - step);
    const int from = holderOf(current, place);
    for (int c = 0; c < std::min(channels, outputs); ++c) {
      float value = take(from, c)[place];
      if (swap > 0.0f)
        value += (take(holderOf(before, place), c)[place] - value) * swap;
      out[c][frame] += value * gain;
    }
    swap = std::max(0.0f, swap - step);
    return plays ? static_cast<float>(static_cast<double>(place) / lasts)
                 : 0.0f;
  }
};

PhAudioLooper::PhAudioLooper(std::shared_ptr<PhAudioLooperLink> link,
                             double longest, int undos)
    : _link(std::move(link)), _longest(longest), _undos(undos),
      _tape(std::make_unique<Tape>()) {
  _tape->seen = _link->told();
}

PhAudioLooper::~PhAudioLooper() { _link->isGone(_tape.get()); }

void PhAudioLooper::prepare(const PhAudioProcessSetup &setup) {
  Tape &tape = *_tape;
  tape.sampleRate = std::max(1, setup.sampleRate);
  // The last output says how far the loop is.
  tape.channels = std::max(1, setup.outputChannels - 1);
  const auto frames = [&](double seconds) {
    return std::max<int64_t>(1, std::llround(seconds * tape.sampleRate));
  };
  tape.room = frames(_longest);
  tape.fade = frames(kFade);
  tape.late = frames(kLate);
  tape.held = tape.room + tape.fade + 2;
  tape.pastFrames = tape.late + tape.fade + 2;
  tape.takes.assign(
      static_cast<size_t>(std::max(0, _undos)) + 1,
      std::vector<float>(static_cast<size_t>(tape.held * tape.channels), 0.0f));
  tape.past.assign(static_cast<size_t>(tape.pastFrames * tape.channels), 0.0f);
  tape.clear();
}

void PhAudioLooper::reset() {
  _tape->clear();
  std::ranges::fill(_tape->past, 0.0f);
}

void PhAudioLooper::takeOver(PhAudioProcessor &previous) {
  auto *from = dynamic_cast<PhAudioLooper *>(&previous);
  if (!from || from->_link != _link)
    return;
  if (from->_tape->channels == _tape->channels &&
      from->_tape->room == _tape->room &&
      from->_tape->sampleRate == _tape->sampleRate &&
      from->_tape->takes.size() == _tape->takes.size())
    _tape.swap(from->_tape);
  else
    _tape->seen = from->_tape->seen;
}

void PhAudioLooper::process(const PhAudioProcessBlock &block) {
  Tape &tape = *_tape;
  const PhAudioPort in = block.inputPort(0);
  const PhAudioPort pedals = block.inputPort(1);
  const PhAudioPort sound = block.outputPort(0);
  const PhAudioPort phases = block.outputPort(1);
  const auto wait =
      static_cast<Wait>(static_cast<int>(phParameter(block, Quantize)));
  const double bars = std::floor(phParameter(block, Bars));
  const float keep = std::clamp(phParameter(block, Keep), 0.0f, 1.0f);
  const bool through = phParameter(block, Through) != 0.0f;
  const float *pedal =
      pedals.connected ? phPinChannel(block, pedals, 0) : nullptr;

  // Another wait while something is being recorded would tear it.
  if (tape.turnCount == 0 && tape.level <= 0.0f && !tape.isOpen)
    tape.later = std::llround(
        std::clamp<double>(phParameter(block, Later), 0.0, kMostLater) *
        tape.sampleRate);
  if (tape.isCopying())
    tape.copyUpTo(tape.copied + kCopied);

  const PhAudioTransport &music = block.transport;
  const double unit = wait == Wait::Bar ? music.bar : 1.0;
  Tape::Clock clock;
  clock.perFrame = music.playing ? music.perFrame : 0.0;
  clock.bar = music.bar;
  const uint64_t told = _link->told();

  for (int f = 0; f < block.frames; ++f) {
    if (wait != Wait::No && music.playing && music.perFrame > 0.0) {
      const double quarter = music.quarter + music.perFrame * f;
      const double beats = std::floor(quarter / unit);
      clock.counts = true;
      // Before it has begun there is no beat to have missed.
      clock.since = beats * unit < music.start
                        ? unit / music.perFrame
                        : (quarter - beats * unit) / music.perFrame;
      clock.isMeant = clock.since <= std::min(static_cast<double>(tape.late),
                                              unit / music.perFrame / 4.0);
    }

    const size_t row =
        static_cast<size_t>((tape.now % tape.pastFrames) * tape.channels);
    for (int c = 0; c < tape.channels; ++c) {
      const float *from = phPinChannel(block, in, c);
      tape.past[row + static_cast<size_t>(c)] = from ? numberOf(from[f]) : 0.0f;
    }

    if (tape.clearing && tape.gain <= 0.0f)
      tape.clear();
    while (!tape.clearing && tape.seen < told)
      tape.press(_link->next(tape.seen), clock);
    const bool down = pedal && numberOf(pedal[f]) > 0.0f;
    if (down && !tape.pedalDown && !tape.clearing)
      tape.press(PhAudioLooperCommand::Record, clock);
    tape.pedalDown = down;

    if (tape.state == State::Waiting && (!clock.counts || clock.since < 1.0)) {
      const double moment =
          static_cast<double>(tape.now) - (clock.counts ? clock.since : 0.0);
      if (tape.due == Tape::Due::Recording)
        tape.beginRecording(moment, clock);
      else
        tape.beginPlaying(moment, tape.due == Tape::Due::Overdubbing);
    }
    if (tape.state == State::Recording)
      tape.watchEnd(clock, bars);

    tape.write(keep);
    for (int c = 0; c < sound.channels; ++c) {
      block.output[sound.first + c][f] =
          through && c < tape.channels ? tape.heard(tape.now, c) : 0.0f;
    }
    const float phase =
        tape.play(block.output + sound.first, sound.channels, f);
    if (phases.channels > 0)
      block.output[phases.first][f] = phase;
    ++tape.now;
  }

  if (!_link->speaks(_tape.get()))
    return;
  _link->state.store(tape.state, std::memory_order_relaxed);
  _link->length.store(tape.lasts / tape.sampleRate, std::memory_order_relaxed);
  _link->undos.store(tape.undos, std::memory_order_relaxed);
  _link->redos.store(tape.redos, std::memory_order_relaxed);
  _link->passes.store(tape.passes, std::memory_order_release);
}
