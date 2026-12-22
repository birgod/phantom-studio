#include "graph/nodes/signal/PhSignalDistortionNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

class DistortionProcessor : public PhAudioProcessor {
private:
  PhSignalDistortionShape _shape;
  PhAudioGlide _drive;
  PhAudioGlide _level;
  PhAudioGlide _mix;

  float bent(float x) const {
    switch (_shape) {
    case PhSignalDistortionShape::Soft:
      return std::tanh(x);
    case PhSignalDistortionShape::Hard:
      return std::clamp(x, -1.0f, 1.0f);
    case PhSignalDistortionShape::Fold: {
      const float t = (x + 1.0f) * 0.25f;
      return 1.0f - 4.0f * std::abs(t - std::floor(t) - 0.5f);
    }
    case PhSignalDistortionShape::Wrap: {
      const float t = (x + 1.0f) * 0.5f;
      return 2.0f * (t - std::floor(t)) - 1.0f;
    }
    }
    return x;
  }

public:
  explicit DistortionProcessor(PhSignalDistortionShape shape) : _shape(shape) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    for (PhAudioGlide *glide : {&_drive, &_level, &_mix})
      glide->prepare(0.005, std::max(1, setup.sampleRate));
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<DistortionProcessor *>(&previous)) {
      _drive.takeOver(from->_drive);
      _level.takeOver(from->_level);
      _mix.takeOver(from->_mix);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    _drive.setTarget(phDecibelsToGain(phParameter(block, 0)));
    _level.setTarget(phDecibelsToGain(phParameter(block, 1)));
    _mix.setTarget(phParameter(block, 2));
    for (int f = 0; f < block.frames; ++f) {
      const auto drive = static_cast<float>(_drive.next());
      const auto level = static_cast<float>(_level.next());
      const auto mix = static_cast<float>(_mix.next());
      for (int c = 0; c < block.outputChannels; ++c) {
        const float *input = phPinChannel(block, in, c);
        const float x = input ? input[f] : 0.0f;
        block.output[c][f] = x + (bent(x * drive) * level - x) * mix;
      }
    }
  }
};

class BitcrusherProcessor : public PhAudioProcessor {
private:
  std::vector<float> _held;
  double _due = 0.0; // how much of a sample of the lower rate has gone by
  int _sampleRate = 48000;
  PhAudioGlide _mix;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _held.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), 0.0f);
    _due = 1.0;
    _mix.prepare(0.005, _sampleRate);
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<BitcrusherProcessor *>(&previous);
    if (!from || from->_held.size() != _held.size())
      return;
    _held.swap(from->_held);
    _due = from->_due;
    _mix.takeOver(from->_mix);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const float steps = std::exp2(std::max(1.0f, phParameter(block, 0)) - 1.0f);
    const double rate = std::max(20.0f, phParameter(block, 1));
    _mix.setTarget(phParameter(block, 2));
    const int channels =
        std::min(static_cast<int>(_held.size()), block.outputChannels);
    for (int f = 0; f < block.frames; ++f) {
      const bool take = _due >= 1.0;
      if (take)
        _due -= std::floor(_due);
      _due += rate / _sampleRate;
      const auto mix = static_cast<float>(_mix.next());
      for (int c = 0; c < channels; ++c) {
        const float *input = phPinChannel(block, in, c);
        const float x = input ? input[f] : 0.0f;
        if (take)
          _held[c] = std::round(x * steps) / steps;
        block.output[c][f] = x + (_held[c] - x) * mix;
      }
    }
  }
};

} // namespace

PhSignalDistortionNode::PhSignalDistortionNode()
    : PhSignalSettingsNode("Distortion", {12.0f, 0.0f, 1.0f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

void PhSignalDistortionNode::setShape(PhSignalDistortionShape shape) {
  if (_shape == shape)
    return;
  _shape = shape;
  notifyPropertyChanged("shape");
}

uint64_t PhSignalDistortionNode::processorSignature() const {
  return static_cast<uint64_t>(_shape);
}

std::unique_ptr<PhAudioProcessor>
PhSignalDistortionNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<DistortionProcessor>(_shape);
}

PhSignalBitcrusherNode::PhSignalBitcrusherNode()
    : PhSignalSettingsNode("Bitcrusher", {8.0f, 12000.0f, 1.0f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalBitcrusherNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<BitcrusherProcessor>();
}

PH_REGISTRATION {
  PhEnum<PhSignalDistortionShape>("SignalDistortionShape")
      .module("Graph")
      .value("Soft", PhSignalDistortionShape::Soft)
      .value("Hard", PhSignalDistortionShape::Hard)
      .value("Fold", PhSignalDistortionShape::Fold)
      .value("Wrap", PhSignalDistortionShape::Wrap);

  PhType<PhSignalDistortionNode>("SignalDistortionNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Bends what is loud, which adds overtones: warm, harsh or "
                "metallic by the shape.")
      .property("shape", &PhSignalDistortionNode::shape,
                &PhSignalDistortionNode::setShape)
      .meta(PhMeta::Description,
            "What becomes of what goes past the top: rounded off (Soft), "
            "cut off (Hard), turned back (Fold), or in again from the other "
            "side (Wrap).")
      .property("drive", &PhSignalDistortionNode::drive,
                &PhSignalDistortionNode::setDrive)
      .meta(PhMeta::Description, "How loud it is made before it is bent.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -24.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 1.0)
      .property("level", &PhSignalDistortionNode::level,
                &PhSignalDistortionNode::setLevel)
      .meta(PhMeta::Description, "How loud what comes out is.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("mix", &PhSignalDistortionNode::mix,
                &PhSignalDistortionNode::setMix)
      .meta(PhMeta::Description, "How much of what is heard is bent.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhSignalBitcrusherNode>("SignalBitcrusherNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Fewer steps and fewer samples, as an old sampler or a toy "
                "has.")
      .property("bits", &PhSignalBitcrusherNode::bits,
                &PhSignalBitcrusherNode::setBits)
      .meta(PhMeta::Description, "How finely loudness is told apart.")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 1.0)
      .property("rate", &PhSignalBitcrusherNode::rate,
                &PhSignalBitcrusherNode::setRate)
      .meta(PhMeta::Description, "How many samples a second are left.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 20.0)
      .meta(PhMeta::Max, 192000.0)
      .meta(PhMeta::Step, 100.0)
      .property("mix", &PhSignalBitcrusherNode::mix,
                &PhSignalBitcrusherNode::setMix)
      .meta(PhMeta::Description, "How much of what is heard is crushed.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);
}
