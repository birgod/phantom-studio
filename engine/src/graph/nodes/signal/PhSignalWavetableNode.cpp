#include "graph/nodes/signal/PhSignalWavetableNode.hpp"

#include "audio/PhAudioClip.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioWavetable.hpp"
#include "core/PhHash.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <vector>

namespace {

float numberAt(const float *channel, int frame) {
  return channel && std::isfinite(channel[frame]) ? channel[frame] : 0.0f;
}
// From 0 up to 1, which it never is.
double turn(double phase) {
  phase -= std::floor(phase);
  return phase < 1.0 ? phase : 0.0;
}

class WavetableProcessor : public PhAudioProcessor {
private:
  struct Voice {
    double at = 0.0;   // turns
    double last = 0.0; // where it was read
    double step = 0.0; // how far that moves in a sample, lately
    bool begun = false;
    double known = -1.0; // the step `detail` is for
    PhAudioWavetable::Detail detail;
    int row = -1;
    int before = 0;    // the row that is faded out
    float fade = 0.0f; // how much of it there is
    float value = 0.0f;
    float offset = 0.0f; // what is left of a jump to another table
    bool jumps = false;  // to one, with the next sample
  };
  std::shared_ptr<const PhAudioWavetable> _table;
  std::vector<Voice> _voices; // of each channel
  std::vector<float> _positions;
  std::vector<float> _amplitudes;
  PhAudioGlide _position;
  PhAudioGlide _amplitude;
  float _fadeStep = 1.0f;
  double _follow = 1.0;
  int _sampleRate = 48000;

  float sample(Voice &voice, int channel, double phase, double position,
               bool blends) const {
    const int rows = _table->rows();
    position = std::clamp(position, 0.0, 1.0);
    if (blends) {
      const double place = position * (rows - 1);
      const int row = static_cast<int>(place);
      const auto part = static_cast<float>(place - row);
      voice.row = row;
      voice.fade = 0.0f;
      const float value = _table->read(channel, row, phase, voice.detail);
      if (part <= 0.0f)
        return value;
      return value +
             (_table->read(channel, row + 1, phase, voice.detail) - value) *
                 part;
    }
    const int row = std::min(static_cast<int>(position * rows), rows - 1);
    if (row != voice.row) {
      voice.before = std::clamp(voice.row, 0, rows - 1);
      voice.fade = voice.row >= 0 ? 1.0f : 0.0f;
      voice.row = row;
    }
    float value = _table->read(channel, row, phase, voice.detail);
    if (voice.fade > 0.0f) {
      value +=
          (_table->read(channel, voice.before, phase, voice.detail) - value) *
          voice.fade;
      voice.fade = std::max(0.0f, voice.fade - _fadeStep);
    }
    return value;
  }

public:
  explicit WavetableProcessor(std::shared_ptr<const PhAudioWavetable> table)
      : _table(std::move(table)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _voices.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), {});
    _positions.assign(static_cast<size_t>(std::max(1, setup.blockSize)), 0.0f);
    _amplitudes = _positions;
    _position.prepare(0.005, _sampleRate);
    _amplitude.prepare(0.005, _sampleRate);
    _fadeStep = 1.0f / (0.003f * static_cast<float>(_sampleRate));
    _follow = phApproach(0.001, _sampleRate);
  }
  void reset() override { std::ranges::fill(_voices, Voice{}); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<WavetableProcessor *>(&previous);
    if (!from || from->_voices.size() != _voices.size())
      return;
    _voices.swap(from->_voices);
    _position.takeOver(from->_position);
    _amplitude.takeOver(from->_amplitude);
    if (_table != from->_table)
      for (Voice &voice : _voices) {
        voice.jumps = true;
        voice.known = -1.0;
        voice.row = -1;
        voice.fade = 0.0f;
      }
  }

  void process(const PhAudioProcessBlock &block) override {
    const int frames =
        std::min(block.frames, static_cast<int>(_positions.size()));
    _position.setTarget(phParameter(block, 1));
    _amplitude.setTarget(phParameter(block, 3));
    for (int f = 0; f < frames; ++f) {
      _positions[static_cast<size_t>(f)] = static_cast<float>(_position.next());
      _amplitudes[static_cast<size_t>(f)] =
          static_cast<float>(_amplitude.next());
    }
    const double frequency = phParameter(block, 0);
    const bool blends = phParameter(block, 2) != 0.0f;
    const PhAudioPort phases = block.inputPort(3);
    // Of a jump, what is left after another sample.
    const auto ease = static_cast<float>(1.0 - phApproach(0.001, _sampleRate));

    const int channels =
        std::min(block.outputChannels, static_cast<int>(_voices.size()));
    for (int c = 0; c < channels; ++c) {
      Voice &voice = _voices[static_cast<size_t>(c)];
      const float *fm = phPinChannel(block, block.inputPort(0), c);
      const float *pm = phPinChannel(block, block.inputPort(1), c);
      const float *more = phPinChannel(block, block.inputPort(2), c);
      const float *phase =
          phases.connected ? phPinChannel(block, phases, c) : nullptr;
      const int channel = _table ? c % _table->channels() : 0;
      for (int f = 0; f < frames; ++f) {
        const double step = (frequency + numberAt(fm, f)) / _sampleRate;
        const double at =
            turn((phases.connected ? numberAt(phase, f) : voice.at) +
                 numberAt(pm, f));
        // How fast it goes, whoever moves it: the shorter way round.
        double moved = at - voice.last;
        moved = std::abs(moved - std::round(moved));
        if (!voice.begun)
          voice.step = phases.connected ? 0.0 : std::abs(step);
        else if (!phases.connected && !block.inputPort(1).connected &&
                 !block.inputPort(0).connected)
          voice.step = std::abs(step);
        else
          voice.step += (moved - voice.step) * _follow;
        voice.begun = true;
        voice.last = at;
        voice.at = turn(voice.at + step);

        float value = 0.0f;
        if (_table) {
          if (voice.step != voice.known) {
            voice.detail = _table->detail(voice.step);
            voice.known = voice.step;
          }
          value =
              sample(voice, channel, at,
                     static_cast<double>(_positions[static_cast<size_t>(f)]) +
                         numberAt(more, f),
                     blends) *
              _amplitudes[static_cast<size_t>(f)];
        }
        if (voice.jumps)
          voice.offset = voice.value - value;
        voice.jumps = false;
        value += voice.offset;
        voice.offset =
            std::abs(voice.offset) > 1e-6f ? voice.offset * ease : 0.0f;
        voice.value = value;
        block.output[c][f] = value;
      }
    }
  }
};

} // namespace

struct PhSignalWavetableNode::Impl {
  PhRef<PhAudioClipResource> clip;
  PhAudioWavetable::Cut cut;

  // Making it takes a while, and a chain is built anew at every edit.
  mutable std::shared_ptr<const PhAudioWavetable> table;
  mutable std::shared_ptr<const std::vector<float>> of;
  mutable PhAudioWavetable::Cut cutAs;

  std::shared_ptr<const PhAudioClip> samples() const {
    const auto *resource = clip.get();
    auto held = resource ? resource->clip() : nullptr;
    return held && held->isValid() ? held : nullptr;
  }
  std::shared_ptr<const PhAudioWavetable> ready() const {
    const auto held = samples();
    if (!held) {
      table.reset();
      of.reset();
      return nullptr;
    }
    if (of != held->samples() || cutAs != cut) {
      table = PhAudioWavetable::make(held, cut);
      of = held->samples();
      cutAs = cut;
    }
    return table;
  }
};

PhSignalWavetableNode::PhSignalWavetableNode()
    : PhSignalSettingsNode("Wavetable", {110.0f, 0.0f, 1.0f, 0.5f}),
      _impl(std::make_unique<Impl>()) {
  addSignalInput("fm");
  addSignalInput("pm");
  addSignalInput("rowPosition");
  addSignalInput("phase");
  addSignalOutput("out");
}

PhSignalWavetableNode::~PhSignalWavetableNode() = default;

PhRef<PhAudioClipResource> PhSignalWavetableNode::clip() const {
  return _impl->clip.shared();
}
void PhSignalWavetableNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  notifyPropertyChanged("clip");
}

int PhSignalWavetableNode::rowLength() const { return _impl->cut.rowLength; }
void PhSignalWavetableNode::setRowLength(int samples) {
  samples = std::clamp(samples, 0, 1 << 24);
  if (_impl->cut.rowLength == samples)
    return;
  _impl->cut.rowLength = samples;
  notifyPropertyChanged("rowLength");
}
int PhSignalWavetableNode::rows() const { return _impl->cut.rows; }
void PhSignalWavetableNode::setRows(int count) {
  count = std::clamp(count, 1, PhAudioWavetable::kMostRows);
  if (_impl->cut.rows == count)
    return;
  _impl->cut.rows = count;
  notifyPropertyChanged("rows");
}
float PhSignalWavetableNode::start() const {
  return static_cast<float>(_impl->cut.start);
}
void PhSignalWavetableNode::setStart(float seconds) {
  if (!std::isfinite(seconds) || start() == std::max(0.0f, seconds))
    return;
  _impl->cut.start = std::max(0.0f, seconds);
  notifyPropertyChanged("start");
}
float PhSignalWavetableNode::end() const {
  return static_cast<float>(_impl->cut.end);
}
void PhSignalWavetableNode::setEnd(float seconds) {
  if (!std::isfinite(seconds) || end() == std::max(0.0f, seconds))
    return;
  _impl->cut.end = std::max(0.0f, seconds);
  notifyPropertyChanged("end");
}

PhDiagnostic PhSignalWavetableNode::status() const {
  const auto samples = _impl->samples();
  if (!samples)
    return PhDiagnostic::info("Waiting for a clip.");
  const auto layout = PhAudioWavetable::layoutOf(*samples, _impl->cut);
  if (layout.rows == 0)
    return PhDiagnostic::warning("There is nothing between start and end.");
  if (layout.isCutShort)
    return PhDiagnostic::warning(
        std::format("Only the first {} rows are used.", layout.rows));
  return PhDiagnostic::ok(
      std::format("Rows: {}, of {} samples", layout.rows, layout.rowLength));
}

std::unique_ptr<PhAudioProcessor>
PhSignalWavetableNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<WavetableProcessor>(_impl->ready());
}

int PhSignalWavetableNode::outputPortChannels(int, std::span<const int> inputs,
                                              int) const {
  const auto samples = _impl->samples();
  return std::max(inputs.empty() ? 1 : std::ranges::max(inputs),
                  samples ? samples->channels() : 1);
}

// The samples it reads: a clip that was loaded since, or again, is another.
uint64_t PhSignalWavetableNode::processorSignature() const {
  const auto samples = _impl->samples();
  uint64_t seed =
      samples ? std::bit_cast<uintptr_t>(samples->samples().get()) : 0;
  PhHash::combine(seed, static_cast<uint64_t>(_impl->cut.rowLength));
  PhHash::combine(seed, static_cast<uint64_t>(_impl->cut.rows));
  PhHash::combine(seed, std::bit_cast<uint64_t>(_impl->cut.start));
  PhHash::combine(seed, std::bit_cast<uint64_t>(_impl->cut.end));
  return seed;
}

PH_REGISTRATION {
  using N = PhSignalWavetableNode;
  PhType<N>("SignalWavetableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Wavetable")
      .typeMeta(
          PhMeta::Description,
          "A clip as an oscillator: cut into rows, each of them one turn "
          "of a waveform, with rowPosition going from the first to the last. "
          "A signal at phase reads across a row instead, from 0 to 1.")
      .property("clip", &N::clip, &N::setClip)
      .property("rowLength", &N::rowLength, &N::setRowLength)
      .meta(PhMeta::Description,
            "How many samples a row is. Files made for this mostly have 2048. "
            "0 cuts the clip into as many as Rows says.")
      .meta(PhMeta::Min, 0)
      .property("rows", &N::rows, &N::setRows)
      .meta(PhMeta::Description,
            "Into how many the clip is cut, with a Row Length of 0.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhAudioWavetable::kMostRows)
      .property("start", &N::start, &N::setStart)
      .meta(PhMeta::Description, "Where in the clip the first row begins.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("end", &N::end, &N::setEnd)
      .meta(PhMeta::Description, "Where the last one ends; 0 is its own end.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("frequency", &N::frequency, &N::setFrequency)
      .meta(PhMeta::Description,
            "How many times a second it goes through a row. What comes in at "
            "fm is added.")
      .meta(PhMeta::Unit, "Hz")
      .property("rowPosition", &N::rowPosition, &N::setRowPosition)
      .meta(PhMeta::Description,
            "Which row: 0 is the first and 1 the last. What comes in at "
            "rowPosition is added.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("blend", &N::blend, &N::setBlend)
      .meta(PhMeta::Description,
            "Goes evenly from one row to the next, rather than from one to "
            "another.")
      .property("amplitude", &N::amplitude, &N::setAmplitude)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .readOnlyProperty("status", &N::status);
}
