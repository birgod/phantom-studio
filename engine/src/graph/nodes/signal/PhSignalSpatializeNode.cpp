#include "graph/nodes/signal/PhSignalSpatializeNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioSpatializer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace {

// After those every spatialiser reads.
constexpr size_t kParamWidth = PhSpatialParamCount;
constexpr size_t kParamCount = PhSpatialParamCount + 1;

// Each channel of what comes in, a sound in a place of its own.
class CrowdProcessor : public PhAudioProcessor {
private:
  std::vector<std::unique_ptr<PhAudioProcessor>> _sources;
  std::vector<float> _storage;
  std::vector<float *> _planes;

public:
  explicit CrowdProcessor(
      std::vector<std::unique_ptr<PhAudioProcessor>> sources)
      : _sources(std::move(sources)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    const auto channels =
        static_cast<size_t>(std::max(0, setup.outputChannels));
    const auto frames = static_cast<size_t>(std::max(0, setup.blockSize));
    _storage.assign(channels * frames, 0.0f);
    _planes.clear();
    for (size_t c = 0; c < channels; ++c)
      _planes.push_back(_storage.data() + c * frames);
    PhAudioProcessSetup own = setup;
    own.inputChannels = 1;
    for (const auto &source : _sources)
      source->prepare(own);
  }
  void reset() override {
    for (const auto &source : _sources)
      source->reset();
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<CrowdProcessor *>(&previous);
        from && from->_sources.size() == _sources.size())
      for (size_t i = 0; i < _sources.size(); ++i)
        _sources[i]->takeOver(*from->_sources[i]);
  }

  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
    std::array<float, PhSpatialParamCount> values{};
    for (size_t i = 0; i < values.size(); ++i)
      values[i] = phParameter(block, i);
    const float azimuth = values[PhSpatialParamAzimuth];
    const float width = phParameter(block, kParamWidth);
    const auto count = static_cast<int>(_sources.size());
    // As loud together as one of them, being different sounds.
    values[PhSpatialParamGain] /= std::sqrt(static_cast<float>(count));

    PhAudioProcessBlock own = block;
    own.inputChannels = 1;
    own.output = _planes.data();
    own.params = values.data();
    own.paramCount = static_cast<int>(values.size());
    for (int i = 0; i < std::min(count, block.inputChannels); ++i) {
      // In the middle of an even share of the arc: around a whole circle the
      // last is not where the first is.
      values[PhSpatialParamAzimuth] =
          azimuth +
          width * ((static_cast<float>(i) + 0.5f) / static_cast<float>(count) -
                   0.5f);
      own.input = block.input + i;
      _sources[static_cast<size_t>(i)]->process(own);
      for (int c = 0; c < block.outputChannels; ++c)
        for (int f = 0; f < block.frames; ++f)
          block.output[c][f] += _planes[static_cast<size_t>(c)][f];
    }
  }
};

} // namespace

struct PhSignalSpatializeNode::Impl {
  float azimuth = 0.0f;
  float elevation = 0.0f;
  float distance = 1.0f;
  float gain = 1.0f;
  float width = 0.0f;
  PhSignalSpatialOutput output = PhSignalSpatialOutput::Speakers;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    float values[kParamCount];
    values[PhSpatialParamAzimuth] = azimuth;
    values[PhSpatialParamElevation] = elevation;
    values[PhSpatialParamDistance] = distance;
    values[PhSpatialParamGain] = gain;
    values[kParamWidth] = width;
    parameters->publish(values, kParamCount);
  }
};

PhSignalSpatializeNode::PhSignalSpatializeNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Spatialize");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalSpatializeNode::~PhSignalSpatializeNode() = default;

float PhSignalSpatializeNode::azimuth() const { return _impl->azimuth; }
void PhSignalSpatializeNode::setAzimuth(float radians) {
  if (_impl->azimuth == radians)
    return;
  _impl->azimuth = radians;
  _impl->publish();
  notifyPropertyChanged("azimuth");
}

float PhSignalSpatializeNode::elevation() const { return _impl->elevation; }
void PhSignalSpatializeNode::setElevation(float radians) {
  if (_impl->elevation == radians)
    return;
  _impl->elevation = radians;
  _impl->publish();
  notifyPropertyChanged("elevation");
}

float PhSignalSpatializeNode::distance() const { return _impl->distance; }
void PhSignalSpatializeNode::setDistance(float metres) {
  if (_impl->distance == metres)
    return;
  _impl->distance = metres;
  _impl->publish();
  notifyPropertyChanged("distance");
}

float PhSignalSpatializeNode::gain() const { return _impl->gain; }
void PhSignalSpatializeNode::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  _impl->publish();
  notifyPropertyChanged("gain");
}

std::unique_ptr<PhAudioProcessor> PhSignalSpatializeNode::createProcessor(
    const PhAudioProcessSetup &setup) const {
  // The layout follows the bus this node was given, which is the device's
  // width.
  const auto spatializer = _impl->output == PhSignalSpatialOutput::Headphones
                               ? phCreateHeadphoneSpatializer()
                               : phCreatePanningSpatializer();
  const PhAudioSpeakerLayout layout =
      phDefaultSpeakerLayout(setup.outputChannels);
  if (_impl->width <= 0.0f || setup.inputChannels < 2)
    return spatializer->createSourceProcessor(layout);
  std::vector<std::unique_ptr<PhAudioProcessor>> sources;
  for (int i = 0; i < setup.inputChannels; ++i)
    sources.push_back(spatializer->createSourceProcessor(layout));
  return std::make_unique<CrowdProcessor>(std::move(sources));
}

PhSignalSpatialOutput PhSignalSpatializeNode::output() const {
  return _impl->output;
}
void PhSignalSpatializeNode::setOutput(PhSignalSpatialOutput output) {
  if (_impl->output == output)
    return;
  _impl->output = output;
  notifyPropertyChanged("output");
}

float PhSignalSpatializeNode::width() const { return _impl->width; }
void PhSignalSpatializeNode::setWidth(float radians) {
  radians = std::isfinite(radians)
                ? std::clamp(radians, 0.0f, 2.0f * std::numbers::pi_v<float>)
                : 0.0f;
  if (_impl->width == radians)
    return;
  _impl->width = radians;
  _impl->publish();
  notifyPropertyChanged("width");
}

uint64_t PhSignalSpatializeNode::processorSignature() const {
  return static_cast<uint64_t>(_impl->output) * 2 +
         (_impl->width > 0.0f ? 1 : 0);
}

std::shared_ptr<const PhAudioParameters>
PhSignalSpatializeNode::parameters() const {
  return _impl->parameters;
}

int PhSignalSpatializeNode::outputChannels(int, int deviceChannels) const {
  // It fills the room, whatever the room is; or two ears.
  return _impl->output == PhSignalSpatialOutput::Headphones ? 2
                                                            : deviceChannels;
}

PH_REGISTRATION {
  PhEnum<PhSignalSpatialOutput>("SignalSpatialOutput")
      .module("Graph")
      .value("Speakers", PhSignalSpatialOutput::Speakers)
      .value("Headphones", PhSignalSpatialOutput::Headphones);

  PhType<PhSignalSpatializeNode>("SignalSpatializeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Puts a sound in a place around the listener, for the "
                "speakers of the bus or for headphones.")
      .property("output", &PhSignalSpatializeNode::output,
                &PhSignalSpatializeNode::setOutput)
      .meta(PhMeta::Description,
            "Speakers lays it between those of the bus. Headphones gives two "
            "channels as two ears would hear it, also from above and behind.")
      .property("azimuth", &PhSignalSpatializeNode::azimuth,
                &PhSignalSpatializeNode::setAzimuth)
      .property("elevation", &PhSignalSpatializeNode::elevation,
                &PhSignalSpatializeNode::setElevation)
      .property("distance", &PhSignalSpatializeNode::distance,
                &PhSignalSpatializeNode::setDistance)
      .property("gain", &PhSignalSpatializeNode::gain,
                &PhSignalSpatializeNode::setGain)
      .property("width", &PhSignalSpatializeNode::width,
                &PhSignalSpatializeNode::setWidth)
      .meta(PhMeta::Description,
            "How wide an arc, in radians, the channels of what comes in are "
            "laid out on, each a sound of its own. 0 mixes them into one.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 6.2832)
      .meta(PhMeta::Step, 0.01);
}
