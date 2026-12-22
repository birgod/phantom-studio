#include "graph/nodes/signal/PhSignalDelayLineNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace {

constexpr size_t kParamTime = 0;
constexpr size_t kParamCount = 1;

constexpr float kLongest = 60.0f;

// What has been heard, the newest last, going round.
struct Line {
  std::vector<float> samples; // one channel after the other
  int channels = 0;
  int length = 0;
  int at = 0; // where the next frame goes

  void prepare(int width, int frames) {
    if (channels == width && length == frames)
      return;
    channels = width;
    length = frames;
    at = 0;
    samples.assign(static_cast<size_t>(channels) * length, 0.0f);
  }
  void clear() { std::ranges::fill(samples, 0.0f); }
  float *channel(int c) {
    return samples.data() + static_cast<size_t>(c) * length;
  }
};

// The whole line, or one end of it when a loop runs through.
class DelayLineProcessor : public PhAudioProcessor {
public:
  enum class End { Both, Read, Write };

private:
  std::shared_ptr<Line> _line;
  End _end;
  float _maximumSeconds;
  int _sampleRate = 48000;
  int _blockSize = 128;
  PhAudioGlide _delay; // in frames

  void write(const PhAudioProcessBlock &block, int frame, int at) {
    for (int c = 0; c < _line->channels; ++c) {
      const float *from = phPinChannel(block, block.inputPort(0), c);
      _line->channel(c)[at] = from ? from[frame] : 0.0f;
    }
  }

  float read(int c, int at, double delay) const {
    const float *line = _line->channel(c);
    const int whole = static_cast<int>(delay);
    const float part = static_cast<float>(delay - whole);
    int newer = at - whole;
    if (newer < 0)
      newer += _line->length;
    const int older = newer > 0 ? newer - 1 : _line->length - 1;
    return line[newer] + (line[older] - line[newer]) * part;
  }

public:
  DelayLineProcessor(std::shared_ptr<Line> line, End end, float maximumSeconds)
      : _line(std::move(line)), _end(end), _maximumSeconds(maximumSeconds) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _blockSize = std::max(1, setup.blockSize);
    // The ends of a loop are as wide as what the reading one gives.
    if (_end != End::Write)
      _line->prepare(
          std::max(1, setup.outputChannels),
          static_cast<int>(std::ceil(_maximumSeconds * _sampleRate)) +
              _blockSize + 2);
    // Most of the way in a tenth of a second.
    _delay.prepare(0.03, _sampleRate);
  }

  void reset() override {
    if (_end != End::Write)
      _line->clear();
  }

  // What is held is the line's, which both ends of a loop have: the reading
  // one brings it over for both.
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<DelayLineProcessor *>(&previous);
    if (!from || _end == End::Write || from->_end == End::Write)
      return;
    if (from->_line->channels != _line->channels ||
        from->_line->length != _line->length)
      return;
    std::swap(*_line, *from->_line);
    _delay.takeOver(from->_delay);
  }

  void process(const PhAudioProcessBlock &block) override {
    Line &line = *_line;
    if (line.length <= 0)
      return;
    if (_end == End::Write) {
      for (int f = 0; f < block.frames; ++f) {
        write(block, f, line.at);
        line.at = (line.at + 1) % line.length;
      }
      return;
    }

    const double shortest = _end == End::Read ? _blockSize : 0.0;
    const double longest =
        std::max(shortest, static_cast<double>(line.length - 2));
    _delay.setTarget(static_cast<double>(phParameter(block, kParamTime)) *
                     _sampleRate);
    // The reading end of a loop is not given what goes into the line.
    const PhAudioPort modulation = block.inputPort(_end == End::Read ? 0 : 1);
    const int channels = std::min(block.outputChannels, line.channels);

    int at = line.at;
    for (int f = 0; f < block.frames; ++f) {
      const double delay = _delay.next();
      if (_end == End::Both)
        write(block, f, at);
      for (int c = 0; c < channels; ++c) {
        const float *by = phPinChannel(block, modulation, c);
        const double wanted = by ? delay + by[f] * _sampleRate : delay;
        block.output[c][f] = read(
            c, at, wanted > shortest ? std::min(wanted, longest) : shortest);
      }
      at = (at + 1) % line.length;
    }
    for (int c = channels; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
    if (_end == End::Both)
      line.at = at;
  }
};

} // namespace

struct PhSignalDelayLineNode::Impl {
  float time = 0.25f;
  float maximumTime = 2.0f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {time};
    parameters->publish(values, kParamCount);
  }
};

PhSignalDelayLineNode::PhSignalDelayLineNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Delay Line");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalDelayLineNode::~PhSignalDelayLineNode() = default;

float PhSignalDelayLineNode::time() const { return _impl->time; }
void PhSignalDelayLineNode::setTime(float seconds) {
  seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
  if (_impl->time == seconds)
    return;
  _impl->time = seconds;
  _impl->publish();
  notifyPropertyChanged("time");
}

float PhSignalDelayLineNode::maximumTime() const { return _impl->maximumTime; }
void PhSignalDelayLineNode::setMaximumTime(float seconds) {
  seconds = std::isfinite(seconds) ? std::clamp(seconds, 0.0f, kLongest) : 0.0f;
  if (_impl->maximumTime == seconds)
    return;
  _impl->maximumTime = seconds;
  notifyPropertyChanged("maximumTime");
}

std::unique_ptr<PhAudioProcessor>
PhSignalDelayLineNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<DelayLineProcessor>(std::make_shared<Line>(),
                                              DelayLineProcessor::End::Both,
                                              _impl->maximumTime);
}

PhSignalLoopEnds
PhSignalDelayLineNode::createLoopEnds(const PhAudioProcessSetup &) const {
  auto line = std::make_shared<Line>();
  return {std::make_unique<DelayLineProcessor>(
              line, DelayLineProcessor::End::Read, _impl->maximumTime),
          std::make_unique<DelayLineProcessor>(
              line, DelayLineProcessor::End::Write, _impl->maximumTime)};
}

std::shared_ptr<const PhAudioParameters>
PhSignalDelayLineNode::parameters() const {
  return _impl->parameters;
}

// How much it has room for is memory, made before it runs.
uint64_t PhSignalDelayLineNode::processorSignature() const {
  return std::bit_cast<uint32_t>(_impl->maximumTime);
}

PH_REGISTRATION {
  PhType<PhSignalDelayLineNode>("SignalDelayLineNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Gives back what it is given, later. In a loop with a gain "
                "below 1, an echo. What comes in at modulation is added to the "
                "time, in seconds.")
      .property("time", &PhSignalDelayLineNode::time,
                &PhSignalDelayLineNode::setTime)
      .meta(PhMeta::Description, "How much later, in seconds.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("maximumTime", &PhSignalDelayLineNode::maximumTime,
                &PhSignalDelayLineNode::setMaximumTime)
      .meta(PhMeta::Description,
            "The longest time there is room for, in seconds. Changing it "
            "empties the line.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.5);
}
