#include "graph/nodes/signal/PhSignalPanNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

class PanProcessor : public PhAudioProcessor {
private:
  PhAudioGlide _pan;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _pan.prepare(0.005, std::max(1, setup.sampleRate));
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<PanProcessor *>(&previous))
      _pan.takeOver(from->_pan);
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 2)
      return;
    const PhAudioPort in = block.inputPort(0);
    const float *by = phPinChannel(block, block.inputPort(1), 0);
    const float *left = phPinChannel(block, in, 0);
    const float *right = phPinChannel(block, in, 1);
    const bool mono = in.channels == 1;
    _pan.setTarget(phParameter(block, 0));
    for (int f = 0; f < block.frames; ++f) {
      const double pan =
          std::clamp(_pan.next() + (by ? by[f] : 0.0f), -1.0, 1.0);
      double l = std::min(1.0, 1.0 - pan);
      double r = std::min(1.0, 1.0 + pan);
      if (mono) {
        const double angle = (pan + 1.0) * std::numbers::pi / 4.0;
        l = std::cos(angle);
        r = std::sin(angle);
      }
      block.output[0][f] = left ? left[f] * static_cast<float>(l) : 0.0f;
      block.output[1][f] = right ? right[f] * static_cast<float>(r) : 0.0f;
    }
    for (int c = 2; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

} // namespace

PhSignalPanNode::PhSignalPanNode() : PhSignalSettingsNode("Pan", {0.0f}) {
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalPanNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PanProcessor>();
}

int PhSignalPanNode::outputChannels(int, int) const { return 2; }

PH_REGISTRATION {
  PhType<PhSignalPanNode>("SignalPanNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Puts a sound between left and right. What comes in at "
                "modulation is added to where it is.")
      .property("pan", &PhSignalPanNode::pan, &PhSignalPanNode::setPan)
      .meta(PhMeta::Description, "-1 is left, 1 is right.")
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);
}
