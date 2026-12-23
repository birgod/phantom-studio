#include "audio/dsp/PhAudioFilter.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <utility>

PhAudioBiquad PhAudioBiquad::design(PhAudioFilterType type, double frequency,
                                    double q, double gain, double sampleRate) {
  // Above Nyquist there is no filter to design, so clamp rather than emit
  // coefficients that ring.
  const double corner = std::clamp(frequency, 1.0, sampleRate * 0.49);
  const double w0 = 2.0 * std::numbers::pi * corner / sampleRate;
  const double cosW0 = std::cos(w0);
  const double alpha = std::sin(w0) / (2.0 * std::max(0.0001, q));

  double b0 = 0.0, b1 = 0.0, b2 = 0.0;
  double a0 = 1.0 + alpha;
  double a1 = -2.0 * cosW0;
  double a2 = 1.0 - alpha;
  const double a = std::pow(10.0, gain / 40.0);
  const double slope = 2.0 * std::sqrt(a) * alpha;

  switch (type) {
  case PhAudioFilterType::LowPass:
    b0 = (1.0 - cosW0) / 2.0;
    b1 = 1.0 - cosW0;
    b2 = b0;
    break;
  case PhAudioFilterType::HighPass:
    b0 = (1.0 + cosW0) / 2.0;
    b1 = -(1.0 + cosW0);
    b2 = b0;
    break;
  case PhAudioFilterType::BandPass:
    b0 = alpha;
    b1 = 0.0;
    b2 = -alpha;
    break;
  case PhAudioFilterType::Notch:
    b0 = 1.0;
    b1 = -2.0 * cosW0;
    b2 = 1.0;
    break;
  case PhAudioFilterType::AllPass:
    b0 = 1.0 - alpha;
    b1 = -2.0 * cosW0;
    b2 = 1.0 + alpha;
    break;
  case PhAudioFilterType::Peak:
    b0 = 1.0 + alpha * a;
    b1 = -2.0 * cosW0;
    b2 = 1.0 - alpha * a;
    a0 = 1.0 + alpha / a;
    a2 = 1.0 - alpha / a;
    break;
  case PhAudioFilterType::LowShelf:
    b0 = a * ((a + 1.0) - (a - 1.0) * cosW0 + slope);
    b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cosW0);
    b2 = a * ((a + 1.0) - (a - 1.0) * cosW0 - slope);
    a0 = (a + 1.0) + (a - 1.0) * cosW0 + slope;
    a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cosW0);
    a2 = (a + 1.0) + (a - 1.0) * cosW0 - slope;
    break;
  case PhAudioFilterType::HighShelf:
    b0 = a * ((a + 1.0) + (a - 1.0) * cosW0 + slope);
    b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cosW0);
    b2 = a * ((a + 1.0) + (a - 1.0) * cosW0 - slope);
    a0 = (a + 1.0) - (a - 1.0) * cosW0 + slope;
    a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cosW0);
    a2 = (a + 1.0) - (a - 1.0) * cosW0 - slope;
    break;
  }

  return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

double PhAudioBiquad::decibels(double frequency, double sampleRate) const {
  const std::complex<double> z =
      std::polar(1.0, -2.0 * std::numbers::pi * frequency / sampleRate);
  const double level =
      std::abs((b0 + z * (b1 + z * b2)) / (1.0 + z * (a1 + z * a2)));
  return 20.0 * std::log10(std::max(level, 1e-10));
}

size_t
PhAudioFilterBand::design(std::array<PhAudioBiquad, kMostSections> &sections,
                          double sampleRate) const {
  if (type != PhAudioFilterType::LowPass &&
      type != PhAudioFilterType::HighPass) {
    sections[0] = PhAudioBiquad::design(type, frequency, q, gain, sampleRate);
    return 1;
  }
  // A Butterworth of that order, flat up to its corner when `q` is 0.707. The
  // sharpest of its sections has what `q` is more than that.
  const auto count = static_cast<size_t>(std::clamp(slope / 12, 1, 4));
  const double part = std::numbers::pi / (4.0 * static_cast<double>(count));
  for (size_t i = 0; i < count; ++i) {
    double sharp = 0.5 / std::cos(part * (2.0 * static_cast<double>(i) + 1.0));
    if (i + 1 == count)
      sharp *= q * std::numbers::sqrt2;
    sections[i] =
        PhAudioBiquad::design(type, frequency, sharp, 0.0, sampleRate);
  }
  return count;
}

double PhAudioFilterBand::decibels(double at, double sampleRate) const {
  std::array<PhAudioBiquad, kMostSections> sections;
  const size_t count = design(sections, sampleRate);
  double sum = 0.0;
  for (size_t i = 0; i < count; ++i)
    sum += sections[i].decibels(at, sampleRate);
  return sum;
}

PhAudioFilterCurve::PhAudioFilterCurve(std::vector<PhAudioFilterBand> bands) {
  setBands(std::move(bands));
}

void PhAudioFilterCurve::setBands(std::vector<PhAudioFilterBand> bands) {
  if (bands.size() > kMostBands)
    bands.resize(kMostBands);
  const auto held = [](float value, float least, float most, float otherwise) {
    return std::isfinite(value) ? std::clamp(value, least, most) : otherwise;
  };
  for (PhAudioFilterBand &band : bands) {
    band.frequency = held(band.frequency, 10.0f, 24000.0f, 1000.0f);
    band.gain = held(band.gain, -60.0f, 60.0f, 0.0f);
    band.q = held(band.q, 0.05f, 100.0f, 1.0f);
    band.slope = std::clamp((band.slope + 6) / 12, 1, 4) * 12;
  }
  _bands = std::move(bands);
}

double PhAudioFilterCurve::decibels(double frequency, double sampleRate) const {
  double sum = 0.0;
  for (const PhAudioFilterBand &band : _bands)
    if (band.enabled)
      sum += band.decibels(frequency, sampleRate);
  return sum;
}

PH_REGISTRATION {
  PhEnum<PhAudioFilterType>("SignalFilterType")
      .module("Graph")
      .value("LowPass", PhAudioFilterType::LowPass)
      .value("HighPass", PhAudioFilterType::HighPass)
      .value("BandPass", PhAudioFilterType::BandPass)
      .value("Notch", PhAudioFilterType::Notch)
      .value("AllPass", PhAudioFilterType::AllPass)
      .value("Peak", PhAudioFilterType::Peak)
      .value("LowShelf", PhAudioFilterType::LowShelf)
      .value("HighShelf", PhAudioFilterType::HighShelf);

  PhType<PhAudioFilterBand>("FilterBand")
      .module("Audio")
      .constructor<>()
      .property("type", &PhAudioFilterBand::type)
      .property("frequency", &PhAudioFilterBand::frequency)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 10.0)
      .meta(PhMeta::Max, 24000.0)
      .property("gain", &PhAudioFilterBand::gain)
      .meta(PhMeta::Description,
            "How far a Peak or a shelf raises its part, or lowers it below 0.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 60.0)
      .property("q", &PhAudioFilterBand::q)
      .meta(PhMeta::Description,
            "How narrow it is. 0.707 is flat up to the corner of a LowPass "
            "and a HighPass; more than that rises before it.")
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 100.0)
      .property("slope", &PhAudioFilterBand::slope)
      .meta(PhMeta::Description,
            "How steep a LowPass and a HighPass are, an octave: 12, 24, 36 or "
            "48.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, 12)
      .meta(PhMeta::Max, 48)
      .meta(PhMeta::Step, 12)
      .property("enabled", &PhAudioFilterBand::enabled);
}

PH_REGISTRATION {
  PhType<PhAudioFilterCurve>("FilterCurve")
      .module("Audio")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "What an equaliser does to each frequency: filters, one after "
                "the other.")
      .property("bands", &PhAudioFilterCurve::bands,
                &PhAudioFilterCurve::setBands)
      .meta(PhMeta::Description, "The filters, 12 at the most.");
}
