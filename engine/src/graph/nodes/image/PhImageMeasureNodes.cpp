#include "graph/nodes/image/PhImageMeasureNodes.hpp"

#include "core/PhImage.hpp"
#include "cv/PhPictureMeasure.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <utility>

namespace {

constexpr int kDrawnWidth = 256;
constexpr int kDrawnHeight = 128;

using Names = std::shared_ptr<const PhChannels::Names>;

} // namespace

// ── Histogram ───────────────────────────────────────────────────────────────

struct PhImageHistogramNode::Impl {
  PhPictureHistogramOptions options;
  Names names; // of the steps: the level in the middle of each

  void nameSteps() {
    auto made = std::make_shared<PhChannels::Names>();
    const double range = options.highest - options.lowest;
    for (int i = 0; i < options.steps; ++i)
      made->push_back(std::format(
          "{:.3g}", options.lowest + range * (i + 0.5) / options.steps));
    PhChannels::makeUnique(*made);
    names = std::move(made);
  }
};

PhImageHistogramNode::PhImageHistogramNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Histogram");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
  addOutput("mean", "number");
  addOutput("median", "number");
  addOutput("contrast", "number");
  addOutput("darkest", "number");
  addOutput("brightest", "number");
  addOutput("color", "any");
  addOutput("brightness", "channels");
  addOutput("red", "channels");
  addOutput("green", "channels");
  addOutput("blue", "channels");
  _impl->nameSteps();
}

PhImageHistogramNode::~PhImageHistogramNode() = default;

int PhImageHistogramNode::steps() const { return _impl->options.steps; }
void PhImageHistogramNode::setSteps(int steps) {
  steps = std::clamp(steps, 2, kMostSteps);
  if (_impl->options.steps == steps)
    return;
  _impl->options.steps = steps;
  _impl->nameSteps();
  notifyPropertyChanged("steps");
}

double PhImageHistogramNode::lowest() const { return _impl->options.lowest; }
void PhImageHistogramNode::setLowest(double level) {
  if (!std::isfinite(level) || _impl->options.lowest == level)
    return;
  _impl->options.lowest = level;
  _impl->nameSteps();
  notifyPropertyChanged("lowest");
}

double PhImageHistogramNode::highest() const { return _impl->options.highest; }
void PhImageHistogramNode::setHighest(double level) {
  if (!std::isfinite(level) || _impl->options.highest == level)
    return;
  _impl->options.highest = level;
  _impl->nameSteps();
  notifyPropertyChanged("highest");
}

double PhImageHistogramNode::ignored() const { return _impl->options.ignored; }
void PhImageHistogramNode::setIgnored(double share) {
  share = std::isfinite(share) ? std::clamp(share, 0.0, 0.5) : 0.0;
  if (_impl->options.ignored == share)
    return;
  _impl->options.ignored = share;
  notifyPropertyChanged("ignored");
}

void PhImageHistogramNode::process() {
  const auto image = findInput("image")->value().getAs<PhImage>();
  if (!image || !image->isValid()) {
    for (PhGraphPort *output : outputs())
      output->setValue(PhVariant());
    return;
  }
  const PhPictureHistogram histogram =
      phPictureHistogram(*image, _impl->options);
  findOutput("image")->setValue(
      PhVariant(phDrawHistogram(histogram, kDrawnWidth, kDrawnHeight)));
  findOutput("mean")->setValue(histogram.mean);
  findOutput("median")->setValue(histogram.median);
  findOutput("contrast")->setValue(histogram.contrast);
  findOutput("darkest")->setValue(histogram.darkest);
  findOutput("brightest")->setValue(histogram.brightest);
  findOutput("color")->setValue(
      PhVariant(std::make_shared<PhColor>(histogram.color)));
  constexpr std::array kNames = {"brightness", "red", "green", "blue"};
  for (size_t i = 0; i < kNames.size(); ++i)
    findOutput(kNames[i])->setValue(PhVariant(
        std::make_shared<PhChannels>(_impl->names, histogram.shares[i])));
}

// ── Spectrum ────────────────────────────────────────────────────────────────

struct PhImageSpectrumNode::Impl {
  int resolution = 256;
  PhPictureSpectrumMeter meter;
  Names names; // of the bands: how many waves the coarsest in each is

  void nameBands() {
    auto made = std::make_shared<PhChannels::Names>();
    for (int i = 0; i < PhPictureSpectrumMeter::bandsOf(resolution); ++i)
      made->push_back(std::to_string(1 << i));
    names = std::move(made);
  }
};

PhImageSpectrumNode::PhImageSpectrumNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Spectrum");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
  addOutput("fineness", "number");
  addOutput("angle", "number");
  addOutput("directed", "number");
  addOutput("bands", "channels");
  _impl->nameBands();
}

PhImageSpectrumNode::~PhImageSpectrumNode() = default;

int PhImageSpectrumNode::resolution() const { return _impl->resolution; }
void PhImageSpectrumNode::setResolution(int pixels) {
  pixels = static_cast<int>(std::bit_floor(static_cast<unsigned>(
      std::clamp(pixels, PhPictureSpectrumMeter::kSmallest,
                 PhPictureSpectrumMeter::kLargest))));
  if (_impl->resolution == pixels)
    return;
  _impl->resolution = pixels;
  _impl->nameBands();
  notifyPropertyChanged("resolution");
}

void PhImageSpectrumNode::process() {
  const auto image = findInput("image")->value().getAs<PhImage>();
  if (!image || !image->isValid()) {
    for (PhGraphPort *output : outputs())
      output->setValue(PhVariant());
    return;
  }
  PhPictureSpectrum spectrum =
      _impl->meter.measure(*image, _impl->resolution, /*draws=*/true);
  findOutput("image")->setValue(
      spectrum.image ? PhVariant(std::move(spectrum.image)) : PhVariant());
  findOutput("fineness")->setValue(spectrum.fineness);
  findOutput("angle")->setValue(spectrum.angle);
  findOutput("directed")->setValue(spectrum.directed);
  findOutput("bands")->setValue(PhVariant(
      std::make_shared<PhChannels>(_impl->names, std::move(spectrum.bands))));
}

PH_REGISTRATION {
  PhType<PhImageHistogramNode>("ImageHistogramNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Image")
      .typeMeta(PhMeta::Description,
                "How much of a picture is how bright, drawn as red, green and "
                "blue bars and as channels that add up to 1, and what it comes "
                "to: the mean, the mean colour, the level half of it is "
                "darker than, how far levels are from the mean, and the "
                "darkest and the brightest. As seen on screen, 0 to 1; what is "
                "see-through does not count.")
      .property("steps", &PhImageHistogramNode::steps,
                &PhImageHistogramNode::setSteps)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, PhImageHistogramNode::kMostSteps)
      .meta(PhMeta::Description,
            "How many channels, each named after the level in its middle.")
      .property("lowest", &PhImageHistogramNode::lowest,
                &PhImageHistogramNode::setLowest)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The level the first step begins at. Other than 0 for a picture of "
            "numbers: a depth in metres, say.")
      .property("highest", &PhImageHistogramNode::highest,
                &PhImageHistogramNode::setHighest)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "The level the last step ends at.")
      .property("ignored", &PhImageHistogramNode::ignored,
                &PhImageHistogramNode::setIgnored)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.5)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "How much of the picture to pass over for Darkest and Brightest, "
            "so that a few pixels do not decide. At 0 they do.");

  PhType<PhImageSpectrumNode>("ImageSpectrumNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Image")
      .typeMeta(PhMeta::Description,
                "How coarse or fine what is in a picture is: its contrast in "
                "bands, each named after how many waves of it there are along "
                "the longer side and twice as fine as the one before. Fineness "
                "is 0 when all of it is in the first and 1 in the last; Angle "
                "is the way its lines run, in degrees counterclockwise, and "
                "Directed how much they do, 0 to 1. Drawn, the coarsest waves "
                "are in the middle.")
      .property("resolution", &PhImageSpectrumNode::resolution,
                &PhImageSpectrumNode::setResolution)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, PhPictureSpectrumMeter::kSmallest)
      .meta(PhMeta::Max, PhPictureSpectrumMeter::kLargest)
      .meta(PhMeta::Description,
            "How large the picture is looked at: 32, 64, 128, 256 or 512 a "
            "side. Twice as large has one finer band and takes four times as "
            "long.");
}
