#include "graph/nodes/signal/PhSignalLoudnessNode.hpp"

#include "audio/dsp/PhAudioLoudness.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace {

constexpr std::array<const char *, 5> kReadings = {
    "momentary", "shortTerm", "integrated", "range", "truePeak"};

struct Board {
  std::array<std::atomic<float>, kReadings.size()> readings{};
  std::atomic<uint32_t> resets{0};

  void show(const PhAudioLoudness::Reading &reading) {
    const std::array<double, kReadings.size()> values = {
        reading.momentary, reading.shortTerm, reading.integrated, reading.range,
        reading.truePeak};
    for (size_t i = 0; i < values.size(); ++i)
      readings[i].store(static_cast<float>(values[i]),
                        std::memory_order_relaxed);
  }
};

class LoudnessProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Board> _board;
  PhAudioLoudness _loudness;
  int _sampleRate = 0;
  int _channels = 0;
  uint32_t _resets = 0;

public:
  explicit LoudnessProcessor(std::shared_ptr<Board> board)
      : _board(std::move(board)), _resets(_board->resets.load()) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = setup.sampleRate;
    _channels = setup.inputChannels;
    _loudness.prepare(_sampleRate, _channels);
  }
  // A programme goes on being measured while the patch around it is edited.
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<LoudnessProcessor *>(&previous);
    if (!from || from->_sampleRate != _sampleRate ||
        from->_channels != _channels)
      return;
    std::swap(_loudness, from->_loudness);
    _resets = from->_resets;
  }

  void process(const PhAudioProcessBlock &block) override {
    if (const uint32_t resets = _board->resets.load(std::memory_order_acquire);
        resets != _resets) {
      _resets = resets;
      _loudness.reset();
      _board->show(_loudness.reading());
    }
    if (_loudness.process(block.input, block.inputChannels, block.frames))
      _board->show(_loudness.reading());
  }
};

} // namespace

struct PhSignalLoudnessNode::Impl {
  std::shared_ptr<Board> board = std::make_shared<Board>();
  uint64_t lastReset = 0;
};

PhSignalLoudnessNode::PhSignalLoudnessNode()
    : PhSignalSettingsNode("Loudness", {}), _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("reset");
  addSignalInput("in");
  for (const char *reading : kReadings)
    addOutput(reading, "number");
  _impl->board->show({});
}

PhSignalLoudnessNode::~PhSignalLoudnessNode() = default;

void PhSignalLoudnessNode::reset() {
  _impl->board->resets.fetch_add(1, std::memory_order_release);
}

void PhSignalLoudnessNode::onStart() {
  _impl->board->show({});
  reset();
}

void PhSignalLoudnessNode::process() {
  if (const uint64_t revision = findInput("reset")->revision();
      revision != _impl->lastReset) {
    _impl->lastReset = revision;
    reset();
  }
  for (size_t i = 0; i < kReadings.size(); ++i)
    findOutput(kReadings[i])
        ->setValue(static_cast<double>(
            _impl->board->readings[i].load(std::memory_order_relaxed)));
}

std::unique_ptr<PhAudioProcessor>
PhSignalLoudnessNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<LoudnessProcessor>(_impl->board);
}

PH_REGISTRATION {
  PhType<PhSignalLoudnessNode>("SignalLoudnessNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "How loud a programme is, as broadcasters and streaming "
                "services measure it (EBU R 128, ITU-R BS.1770), in LUFS: "
                "just now, over the last 3 seconds, and as a whole since the "
                "last reset. Range is how far apart its quiet parts and its "
                "loud ones are, and truePeak the highest it went, in dBTP. "
                "Silence is -120.")
      .method("reset", &PhSignalLoudnessNode::reset);
}
