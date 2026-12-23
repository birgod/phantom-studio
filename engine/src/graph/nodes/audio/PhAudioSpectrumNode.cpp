#include "graph/nodes/audio/PhAudioSpectrumNode.hpp"

#include "audio/PhAudioListening.hpp"
#include "audio/PhAudioSpectrum.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

namespace {

constexpr int kMostBands = 512;
constexpr double kLongest = 0.5; // seconds

} // namespace

struct PhAudioSpectrumNode::Impl {
  int bands = 16;
  double lowest = 40.0;
  double highest = 16000.0;
  double window = 0.08;
  PhSpectrumScale scale = PhSpectrumScale::Loudness;
  double floor = -60.0;

  PhAudioSpectrum spectrum;
  std::vector<double> edges;
  std::shared_ptr<const PhChannels::Names> names;

  PhAudioListening sound{kLongest};
  bool stale = true; // the output is of other settings, or of another sound

  size_t windowFrames() const {
    return static_cast<size_t>(
        std::max(4.0, std::round(window * sound.sampleRate())));
  }

  void nameBands() {
    const double low = std::min(lowest, highest);
    const double high = std::max({lowest, highest, low * 1.001});
    edges = PhAudioSpectrum::edges(bands, low, high);
    auto made = std::make_shared<PhChannels::Names>();
    for (size_t i = 0; i + 1 < edges.size(); ++i)
      made->push_back(
          std::format("{}Hz", std::lround(std::sqrt(edges[i] * edges[i + 1]))));
    PhChannels::makeUnique(*made);
    names = std::move(made);
  }

  std::vector<double> levels() {
    const std::vector<float> &heard = sound.heard();
    if (heard.empty())
      return std::vector<double>(names->size(), 0.0);
    const int channels = sound.channels();
    // Before there was a sound it was quiet.
    const size_t wanted = windowFrames() * static_cast<size_t>(channels);
    std::vector<float> stretch(wanted, 0.0f);
    const size_t there = std::min(wanted, heard.size());
    std::copy(heard.end() - static_cast<std::ptrdiff_t>(there), heard.end(),
              stretch.end() - static_cast<std::ptrdiff_t>(there));
    std::vector<double> levels =
        spectrum.measure(stretch, channels, sound.sampleRate(), edges);
    if (scale == PhSpectrumScale::Loudness)
      for (double &level : levels)
        level = level > 0.0 ? std::clamp(1.0 - 20.0 * std::log10(level) / floor,
                                         0.0, 1.0)
                            : 0.0;
    return levels;
  }
};

PhAudioSpectrumNode::PhAudioSpectrumNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Spectrum");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addSignalInput("signal");
  addOutput("bands", "channels");
  _impl->nameBands();
}

PhAudioSpectrumNode::~PhAudioSpectrumNode() = default;

int PhAudioSpectrumNode::bands() const { return _impl->bands; }
void PhAudioSpectrumNode::setBands(int bands) {
  bands = std::clamp(bands, 1, kMostBands);
  if (_impl->bands == bands)
    return;
  _impl->bands = bands;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("bands");
}

double PhAudioSpectrumNode::lowest() const { return _impl->lowest; }
void PhAudioSpectrumNode::setLowest(double hertz) {
  hertz = std::isfinite(hertz) ? std::clamp(hertz, 1.0, 96000.0) : 1.0;
  if (_impl->lowest == hertz)
    return;
  _impl->lowest = hertz;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("lowest");
}

double PhAudioSpectrumNode::highest() const { return _impl->highest; }
void PhAudioSpectrumNode::setHighest(double hertz) {
  hertz = std::isfinite(hertz) ? std::clamp(hertz, 1.0, 96000.0) : 96000.0;
  if (_impl->highest == hertz)
    return;
  _impl->highest = hertz;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("highest");
}

double PhAudioSpectrumNode::window() const { return _impl->window; }
void PhAudioSpectrumNode::setWindow(double seconds) {
  seconds =
      std::isfinite(seconds) ? std::clamp(seconds, 0.005, kLongest) : kLongest;
  if (_impl->window == seconds)
    return;
  _impl->window = seconds;
  _impl->stale = true;
  notifyPropertyChanged("window");
}

PhSpectrumScale PhAudioSpectrumNode::scale() const { return _impl->scale; }
void PhAudioSpectrumNode::setScale(PhSpectrumScale scale) {
  if (_impl->scale == scale)
    return;
  _impl->scale = scale;
  _impl->stale = true;
  notifyPropertyChanged("scale");
}

double PhAudioSpectrumNode::floorLevel() const { return _impl->floor; }
void PhAudioSpectrumNode::setFloorLevel(double decibels) {
  decibels =
      std::isfinite(decibels) ? std::clamp(decibels, -160.0, -1.0) : -160.0;
  if (_impl->floor == decibels)
    return;
  _impl->floor = decibels;
  _impl->stale = true;
  notifyPropertyChanged("floor");
}

bool PhAudioSpectrumNode::isListener() const {
  return wiredInto("signal") != nullptr;
}

void PhAudioSpectrumNode::process() {
  Impl &s = *_impl;
  if (!s.sound.listen(findInput("audio")->value(), isListener()) && !s.stale)
    return;
  s.stale = false;
  findOutput("bands")->setValue(
      PhVariant(std::make_shared<PhChannels>(s.names, s.levels())));
}

std::unique_ptr<PhAudioProcessor>
PhAudioSpectrumNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return _impl->sound.createProcessor(setup);
}

void PhAudioSpectrumNode::onStart() {
  _impl->sound.start();
  _impl->stale = true;
}

void PhAudioSpectrumNode::onUpdate(double deltaTime) {
  _impl->sound.pass(deltaTime);
}

PH_REGISTRATION {
  PhEnum<PhSpectrumScale>("SpectrumScale")
      .module("Graph")
      .value("Loudness", PhSpectrumScale::Loudness)
      .value("Amplitude", PhSpectrumScale::Amplitude);

  PhType<PhAudioSpectrumNode>("AudioSpectrumNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "How loud a sound is from its low notes to its high ones, as "
                "channels named after their frequency. Smooth after it lets "
                "them fall gently.")
      .property("bands", &PhAudioSpectrumNode::bands,
                &PhAudioSpectrumNode::setBands)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostBands)
      .meta(PhMeta::Description, "How many channels it gives.")
      .property("lowest", &PhAudioSpectrumNode::lowest,
                &PhAudioSpectrumNode::setLowest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 96000.0)
      .meta(PhMeta::Description, "Where the first band begins.")
      .property("highest", &PhAudioSpectrumNode::highest,
                &PhAudioSpectrumNode::setHighest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 96000.0)
      .meta(PhMeta::Description, "Where the last one ends.")
      .property("window", &PhAudioSpectrumNode::window,
                &PhAudioSpectrumNode::setWindow)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.005)
      .meta(PhMeta::Max, kLongest)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the sound it looks at: longer tells low notes apart, "
            "shorter is quicker to follow.")
      .property("scale", &PhAudioSpectrumNode::scale,
                &PhAudioSpectrumNode::setScale)
      .meta(PhMeta::Description,
            "Loudness is as it is heard, 0 to 1. Amplitude is the level "
            "itself, which is very small for most of a piece of music.")
      .property("floor", &PhAudioSpectrumNode::floorLevel,
                &PhAudioSpectrumNode::setFloorLevel)
      .meta(PhMeta::EditorVisibleWhen, "scale")
      .meta(PhMeta::EditorVisibleEquals, PhSpectrumScale::Loudness)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -160.0)
      .meta(PhMeta::Max, -1.0)
      .meta(PhMeta::Description, "What is as quiet as this is 0.");
}
