#include "graph/nodes/signal/PhSignalClipPlayerNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioStretch.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphTransportControl.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <climits>
#include <cmath>

namespace {

constexpr int64_t kAtOnce = INT64_MIN;
constexpr int64_t kNever = INT64_MAX;

// What the player was last told, whole: only the last of several commands of
// one frame is seen.
struct Order {
  bool playing = false;
  bool moves = false; // to `position`, rather than going on from where it is
  double position = 0.0;
  int64_t start = kAtOnce; // the frame of the mix clock it starts on
  int64_t until = kNever;  // and the one it is paused on
  bool keeps = false;      // everything as it is, but for `until`
};

// Between the node and whichever processor is its own just now.
class Desk {
private:
  std::atomic<uint32_t> _version{0}; // odd while an order is written
  std::atomic<bool> _playing{false};
  std::atomic<bool> _moves{false};
  std::atomic<double> _position{0.0};
  std::atomic<int64_t> _start{kAtOnce};
  std::atomic<int64_t> _until{kNever};
  std::atomic<bool> _keeps{false};

public:
  // What the audio thread says: the order it carried out last, and where it is.
  std::atomic<uint32_t> done{0};
  std::atomic<double> at{0.0};
  std::atomic<PhPlaybackState> state{PhPlaybackState::Stopped};

  uint32_t version() const { return _version.load(std::memory_order_acquire); }
  bool isPending() const { return version() != done.load(); }

  Order order() const {
    return {_playing.load(), _moves.load(), _position.load(),
            _start.load(),   _until.load(), _keeps.load()};
  }

  void give(const Order &order) {
    _version.fetch_add(1);
    _playing.store(order.playing);
    _moves.store(order.moves);
    _position.store(order.position);
    _start.store(order.start);
    _until.store(order.until);
    _keeps.store(order.keeps);
    _version.fetch_add(1);
  }

  // Audio thread. False when there is none new, or it is being written.
  bool take(uint32_t &seen, Order &into) const {
    const uint32_t before = _version.load();
    if (before == seen || (before & 1u))
      return false;
    const Order given = this->order();
    if (_version.load() != before)
      return false;
    seen = before;
    into = given;
    return true;
  }
};

class ClipProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhAudioClip> _clip; // null: nothing to play yet
  std::shared_ptr<Desk> _desk;
  const PhAudioServer *_clock;

  int _sampleRate = 48000;
  uint32_t _seen = 0;
  double _phase = 0.0; // frames into the clip
  bool _playing = false;
  bool _ended = false;
  int64_t _start = kAtOnce;
  int64_t _until = kNever;
  double _startPhase = 0.0;
  bool _goesOn = false; // until it starts, from where it was
  // The frame of the mix clock this block begins on: the clock itself stands
  // still while the chain goes through its blocks.
  int64_t _mixFrame = INT64_MIN;
  int64_t _into = 0;
  PhAudioGlide _volume;
  // What is left of the jump when it is stopped or moved.
  std::vector<float> _last;
  std::vector<float> _offset;
  float _offsetGain = 0.0f;
  float _velocity = 1.0f; // of the note that plays it
  // At a pitch of its own, whatever the speed.
  PhAudioStretch _stretch;
  bool _stretches = false;
  bool _looped = false; // what is before the part is its end by now

  double frameOf(double seconds) const { return seconds * _clip->sampleRate(); }

  float sampleAt(int channel, double phase, int64_t first, int64_t end,
                 bool wraps) const {
    const auto whole = static_cast<int64_t>(std::floor(phase));
    const auto t = static_cast<float>(phase - static_cast<double>(whole));
    const float *samples = _clip->samples()->data();
    const int channels = _clip->channels();
    const auto at = [&](int64_t frame) {
      if (wraps && frame >= end)
        frame = first + (frame - first) % (end - first);
      return frame >= 0 && frame < _clip->frameCount()
                 ? samples[frame * channels + channel]
                 : 0.0f;
    };
    if (t == 0.0f)
      return at(whole);
    // Through four of them (Catmull-Rom), so that a slow or a fast clip is not
    // dulled the way a straight line between two would.
    const float a = at(whole - 1);
    const float b = at(whole);
    const float c = at(whole + 1);
    const float d = at(whole + 2);
    return b + 0.5f * t *
                   (c - a +
                    t * (2.0f * a - 5.0f * b + 4.0f * c - d +
                         t * (3.0f * (b - c) + d - a)));
  }

  // Where a start that waits will begin; what went on until then is over.
  void begin() {
    if (!_goesOn)
      return;
    jump();
    _phase = _startPhase;
    _velocity = 1.0f;
    _goesOn = false;
  }

  void obey(const Order &order) {
    _until = order.until;
    if (order.keeps)
      return;
    const bool waits = order.playing && order.start != kAtOnce;
    const bool sounds = _playing && (_start == kAtOnce || _goesOn);
    _goesOn = waits && order.moves && sounds;
    _playing = order.playing;
    _start = order.playing ? order.start : kAtOnce;
    if (_goesOn) {
      _startPhase = frameOf(order.position);
      return;
    }
    if (order.moves || !order.playing || waits)
      jump();
    if (order.moves) {
      _phase = frameOf(order.position);
      _ended = false;
      _velocity = 1.0f;
    }
  }

  void jump() {
    for (size_t c = 0; c < _last.size(); ++c)
      _offset[c] = _last[c];
    _offsetGain = 1.0f;
    _stretch.reset();
    _looped = false;
  }

  void report() {
    _desk->at.store(_clip ? _phase / _clip->sampleRate() : 0.0,
                    std::memory_order_relaxed);
    _desk->state.store(_playing       ? PhPlaybackState::Playing
                       : _ended       ? PhPlaybackState::Ended
                       : _phase > 0.0 ? PhPlaybackState::Paused
                                      : PhPlaybackState::Stopped,
                       std::memory_order_relaxed);
    _desk->done.store(_seen, std::memory_order_release);
  }

public:
  ClipProcessor(std::shared_ptr<const PhAudioClip> clip,
                std::shared_ptr<Desk> desk, const PhAudioServer *clock)
      : _clip(std::move(clip)), _desk(std::move(desk)), _clock(clock) {
    // It goes on from what the last one said, should it take nothing over.
    _seen = _desk->done.load();
    _playing = _desk->state.load() == PhPlaybackState::Playing;
    _ended = _desk->state.load() == PhPlaybackState::Ended;
    if (_clip)
      _phase = frameOf(_desk->at.load());
  }

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _volume.prepare(0.005, _sampleRate);
    _last.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), 0.0f);
    _offset.assign(_last.size(), 0.0f);
    _stretch.prepare(static_cast<int>(_last.size()));
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<ClipProcessor *>(&previous);
    if (!from)
      return;
    _seen = from->_seen;
    _playing = from->_playing;
    _ended = from->_ended;
    _start = from->_start;
    _until = from->_until;
    _goesOn = from->_goesOn;
    _mixFrame = from->_mixFrame;
    _into = from->_into;
    _velocity = from->_velocity;
    _volume.takeOver(from->_volume);
    if (_clip && from->_clip) {
      _phase = frameOf(from->_phase / from->_clip->sampleRate());
      _startPhase = frameOf(from->_startPhase / from->_clip->sampleRate());
    }
    if (from->_last.size() == _last.size()) {
      _last.swap(from->_last);
      _offset.swap(from->_offset);
      _offsetGain = from->_offsetGain;
      _stretch.takeOver(from->_stretch);
      _stretches = from->_stretches;
      _looped = from->_looped;
      if (_clip != from->_clip)
        jump();
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const int64_t mixFrame = _clock ? _clock->mixFrame() : 0;
    _into = mixFrame == _mixFrame ? _into : 0;
    _mixFrame = mixFrame;
    const int64_t begins = mixFrame + _into;
    _into += block.frames;

    // With no samples yet an order waits for them rather than pass unheard.
    if (!_clip) {
      for (int c = 0; c < block.outputChannels; ++c)
        std::fill_n(block.output[c], block.frames, 0.0f);
      return;
    }

    Order order;
    if (_desk->take(_seen, order))
      obey(order);

    const int64_t length = _clip->frameCount();
    const double ratio = static_cast<double>(_clip->sampleRate()) / _sampleRate;
    double rate = phParameter(block, 0) * ratio;
    // With the music, when it says how fast it was recorded.
    if (const float tempo = phParameter(block, 8); tempo > 0.0f) {
      const double beats = block.transport.perFrame * _sampleRate * 60.0;
      if (beats > 0.0)
        rate *= beats / tempo;
    }
    if (const bool stretches = phParameter(block, 6) != 0.0f;
        stretches != _stretches) {
      jump();
      _stretches = stretches;
    }
    const double step = ratio * std::exp2(phParameter(block, 7) / 12.0);
    const bool loop = phParameter(block, 2) != 0.0f;
    auto first =
        static_cast<int64_t>(std::llround(frameOf(phParameter(block, 3))));
    auto end =
        static_cast<int64_t>(std::llround(frameOf(phParameter(block, 4))));
    if (end <= 0 || end > length)
      end = length;
    if (first >= end)
      first = 0;
    _volume.setTarget(phParameter(block, 5) != 0.0f ? 0.0f
                                                    : phParameter(block, 1));
    const float *by = phPinChannel(block, block.inputPort(0), 0);
    const PhAudioPort scrub = block.inputPort(1);
    const float *place =
        scrub.connected ? phPinChannel(block, scrub, 0) : nullptr;
    const float fade = 1.0f / (0.003f * static_cast<float>(_sampleRate));
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_last.size()));
    const PhAudioEventList &notes = block.eventsIn();
    size_t note = 0;

    for (int f = 0; f < block.frames; ++f) {
      for (; note < notes.size() && notes[note].offset <= f; ++note)
        if (notes[note].type == PhAudioEventType::NoteOn) {
          jump();
          _phase = static_cast<double>(rate < 0.0 ? end - 1 : first);
          _playing = true;
          _ended = false;
          _start = kAtOnce;
          _until = kNever;
          _goesOn = false;
          _velocity = notes[note].value;
        }
      if (begins + f >= _until) {
        _until = kNever;
        // One that waits to start again still does.
        if (_start != kAtOnce) {
          begin();
        } else if (_playing) {
          jump();
          _playing = false;
        }
      }
      if (_start != kAtOnce && begins + f >= _start) {
        begin();
        // Told too late, it starts where it would have been by now.
        _phase += static_cast<double>(begins + f - _start) * rate;
        _start = kAtOnce;
      }
      bool sounds = place || (_playing && (_start == kAtOnce || _goesOn));
      const auto volume = static_cast<float>(_volume.next());

      double phase = _phase;
      if (place) {
        phase = std::isfinite(place[f]) ? std::clamp(place[f], 0.0f, 1.0f) *
                                              static_cast<double>(length - 1)
                                        : 0.0;
      } else if (sounds &&
                 (phase >= static_cast<double>(end) ||
                  phase < (loop ? static_cast<double>(first) : 0.0))) {
        const double span = static_cast<double>(end - first);
        // What is before the part is played on the way to it.
        const bool leadIn = rate >= 0.0 && phase >= 0.0 && phase < first;
        if (loop && !leadIn) {
          phase = std::fmod(phase - static_cast<double>(first), span);
          phase += static_cast<double>(phase < 0.0 ? end : first);
          _looped = true;
        } else if (!loop && _goesOn) {
          begin();
          phase = _phase;
          sounds = false;
        } else if (!loop) {
          jump();
          _playing = false;
          _ended = true;
          phase = phase < 0.0 ? 0.0 : static_cast<double>(end);
        }
        _phase = phase;
      }

      const bool heard = place || (sounds && _playing);
      const double moves =
          rate + (by && std::isfinite(by[f]) ? by[f] * ratio : 0.0);
      const bool wraps = loop && !place;
      if (heard && _stretches) {
        const double span = static_cast<double>(end - first);
        _stretch.advance(
            [&](int ahead) { return place ? phase : phase + moves * ahead; },
            [&](int channel, double at) {
              if (wraps && _looped && at < static_cast<double>(first))
                at +=
                    span * std::ceil((static_cast<double>(first) - at) / span);
              return sampleAt(std::min(channel, _clip->channels() - 1), at,
                              first, end, wraps);
            },
            step);
      }
      for (int c = 0; c < channels; ++c) {
        float value = 0.0f;
        if (heard && _stretches)
          value = volume * _velocity * _stretch.sample(c);
        else if (heard)
          value = volume * _velocity *
                  sampleAt(std::min(c, _clip->channels() - 1), phase, first,
                           end, wraps);
        value += _offset[c] * _offsetGain;
        block.output[c][f] = value;
        _last[c] = value;
      }
      _offsetGain = std::max(0.0f, _offsetGain - fade);
      if (heard && _stretches)
        _stretch.next();
      if (heard && !place)
        _phase += moves;
    }
    report();
  }
};

// What a transport's orders are of the desk.
class ClipTransport : public PhTransport {
private:
  PhSignalClipPlayerNode &_node;
  // The orders since the audio thread last looked are one.
  Order pending() const {
    Order order;
    if (desk->isPending()) {
      order = desk->order();
      order.until = kNever;
      order.keeps = false;
      return order;
    }
    order.playing = desk->state.load() == PhPlaybackState::Playing;
    return order;
  }

public:
  std::shared_ptr<Desk> desk = std::make_shared<Desk>();

  explicit ClipTransport(PhSignalClipPlayerNode &node) : _node(node) {}

  void play() override {
    Order order = pending();
    order.playing = true;
    order.start = kAtOnce;
    // From where it is, but for one that ran out.
    if (!order.moves && playbackState() == PhPlaybackState::Ended) {
      order.moves = true;
      order.position = beginning();
    }
    desk->give(order);
  }
  void pause() override {
    Order order = pending();
    order.playing = false;
    desk->give(order);
  }
  void stop() override { desk->give({.moves = true}); }
  void seek(double seconds) override {
    Order order = pending();
    order.moves = true;
    order.position = std::clamp(seconds, 0.0, std::max(0.0, duration()));
    desk->give(order);
  }
  void playAt(double mixTime, double position) override {
    auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
    desk->give(
        {true, true, std::max(0.0, position),
         server ? std::llround(mixTime * server->sampleRate()) : kAtOnce});
  }
  bool pauseAt(double mixTime) override {
    auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
    if (!server || !isPlaying())
      return false;
    Order order;
    if (desk->isPending()) {
      order = desk->order();
    } else {
      order.playing = true;
      order.keeps = true;
    }
    order.until = std::llround(mixTime * server->sampleRate());
    desk->give(order);
    return true;
  }

  PhPlaybackState playbackState() const override {
    if (!desk->isPending())
      return desk->state.load();
    const Order order = desk->order();
    return order.playing          ? PhPlaybackState::Playing
           : order.position > 0.0 ? PhPlaybackState::Paused
                                  : PhPlaybackState::Stopped;
  }
  double position() const override {
    const Order order = desk->order();
    return desk->isPending() && order.moves ? order.position : desk->at.load();
  }
  double duration() const override {
    const auto resource = _node.clip().shared();
    const auto clip = resource ? resource->clip() : nullptr;
    return clip && clip->isValid() ? clip->duration() : 0.0;
  }
  // Backwards, the end is where it begins.
  double beginning() const { return _node.rate() < 0.0f ? duration() : 0.0; }

  void setLoop(bool loop) override { _node.setLoop(loop); }
  bool loop() const override { return _node.loop(); }
  void setRate(double rate) override {
    _node.setRate(static_cast<float>(rate));
  }
  double rate() const override { return _node.rate(); }
  void setMute(bool mute) override { _node.setMute(mute); }
  bool mute() const override { return _node.mute(); }
  void setVolume(float volume) override { _node.setVolume(volume); }
  float volume() const override { return _node.volume(); }
};

} // namespace

struct PhSignalClipPlayerNode::Impl {
  explicit Impl(PhSignalClipPlayerNode &node) : transport(node) {}

  PhRef<PhAudioClipResource> clip;
  ClipTransport transport;
  PhGraphTransportControl control;
  bool playOnStart = false;

  std::shared_ptr<const PhAudioClip> samples() const {
    const auto *resource = clip.get();
    auto held = resource ? resource->clip() : nullptr;
    return held && held->isValid() ? held : nullptr;
  }
};

PhSignalClipPlayerNode::PhSignalClipPlayerNode()
    : PhSignalSettingsNode("Clip Player", {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                           0.0f, 0.0f, 0.0f}),
      _impl(std::make_unique<Impl>(*this)) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  addSignalInput("modulation");
  addSignalInput("scrub");
  addEventInput("notes");
  addSignalOutput("out");
  PhGraphTransportControl::addStatusPorts(*this);
}

PhSignalClipPlayerNode::~PhSignalClipPlayerNode() = default;

PhRef<PhAudioClipResource> PhSignalClipPlayerNode::clip() const {
  return _impl->clip.shared();
}
void PhSignalClipPlayerNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  notifyPropertyChanged("clip");
}

bool PhSignalClipPlayerNode::playOnStart() const { return _impl->playOnStart; }
void PhSignalClipPlayerNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

const std::string &PhSignalClipPlayerNode::quantize() const {
  return _impl->control.quantize();
}
void PhSignalClipPlayerNode::setQuantize(const std::string &quantize) {
  if (_impl->control.setQuantize(quantize))
    notifyPropertyChanged("quantize");
}
std::string PhSignalClipPlayerNode::quantizeOptions() const {
  return PhGraphTransportControl::quantizeOptions();
}

PhTransport *PhSignalClipPlayerNode::transport() { return &_impl->transport; }

void PhSignalClipPlayerNode::onStart() {
  _impl->control.reset();
  _impl->transport.stop();
  if (_impl->playOnStart) {
    _impl->transport.seek(_impl->transport.beginning());
    _impl->transport.play();
  }
}

void PhSignalClipPlayerNode::onStop() { _impl->transport.stop(); }

void PhSignalClipPlayerNode::process() {
  _impl->control.apply(*this, _impl->transport);
  _impl->control.report(*this, _impl->transport.playbackState(),
                        _impl->transport.position());
}

std::unique_ptr<PhAudioProcessor>
PhSignalClipPlayerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ClipProcessor>(
      _impl->samples(), _impl->transport.desk,
      PhEngine::instance().findSubsystem<PhAudioServer>());
}

int PhSignalClipPlayerNode::outputChannels(int, int) const {
  const auto samples = _impl->samples();
  return samples ? samples->channels() : 1;
}

// The samples it reads: a clip that was loaded since, or again, is another.
uint64_t PhSignalClipPlayerNode::processorSignature() const {
  const auto samples = _impl->samples();
  return samples ? std::bit_cast<uintptr_t>(samples->samples().get()) : 0;
}

PH_REGISTRATION {
  PhType<PhSignalClipPlayerNode>("SignalClipPlayerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "An audio clip played into the patch, at any speed and round "
                "a part of it. What comes in at modulation is added to the "
                "speed; a signal at scrub reads the clip instead, 0 its start "
                "and 1 its end.")
      .property("clip", &PhSignalClipPlayerNode::clip,
                &PhSignalClipPlayerNode::setClip)
      .property("rate", &PhSignalClipPlayerNode::rate,
                &PhSignalClipPlayerNode::setRate)
      .meta(PhMeta::Description,
            "How fast: 2 is twice as fast and an octave up, and below 0 it "
            "goes backwards. With Keep Pitch it is only faster.")
      .meta(PhMeta::Step, 0.01)
      .property("keepPitch", &PhSignalClipPlayerNode::keepPitch,
                &PhSignalClipPlayerNode::setKeepPitch)
      .meta(PhMeta::Description,
            "Another speed leaves the pitch as it was recorded. A scrub then "
            "is heard at that pitch too, and standing still as a tone.")
      .property("pitch", &PhSignalClipPlayerNode::pitch,
                &PhSignalClipPlayerNode::setPitch)
      .meta(PhMeta::Description, "How much higher it is, at the same speed.")
      .meta(PhMeta::Unit, "st")
      .meta(PhMeta::Min, -48.0)
      .meta(PhMeta::Max, 48.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "keepPitch")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .property("tempo", &PhSignalClipPlayerNode::tempo,
                &PhSignalClipPlayerNode::setTempo)
      .meta(PhMeta::Description,
            "How many beats a minute it was recorded at. It then goes as fast "
            "as the music. 0 has nothing to do with it.")
      .meta(PhMeta::Unit, "bpm")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .property("volume", &PhSignalClipPlayerNode::volume,
                &PhSignalClipPlayerNode::setVolume)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("loop", &PhSignalClipPlayerNode::loop,
                &PhSignalClipPlayerNode::setLoop)
      .property("loopStart", &PhSignalClipPlayerNode::loopStart,
                &PhSignalClipPlayerNode::setLoopStart)
      .meta(PhMeta::Description,
            "Where it goes back to when it loops. What is before it is played "
            "once.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("loopEnd", &PhSignalClipPlayerNode::loopEnd,
                &PhSignalClipPlayerNode::setLoopEnd)
      .meta(PhMeta::Description,
            "Where it ends, looping or not. 0 is the end of the clip.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("playOnStart", &PhSignalClipPlayerNode::playOnStart,
                &PhSignalClipPlayerNode::setPlayOnStart)
      .meta(PhMeta::Description, "Whether it plays as the graph starts.")
      .method("quantizeOptions", &PhSignalClipPlayerNode::quantizeOptions)
      .property("quantize", &PhSignalClipPlayerNode::quantize,
                &PhSignalClipPlayerNode::setQuantize)
      .meta(PhMeta::OptionsMethod, "quantizeOptions")
      .meta(PhMeta::Description,
            "Plays, restarts, stops and pauses on the next such line of the "
            "music, and goes on until then. Empty is at once.");
}
