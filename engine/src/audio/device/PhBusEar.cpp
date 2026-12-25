#include "audio/device/PhBusEar.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhShowClock.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr double kSilence = -200.0; // dB
// How much of the sound is looked at: long enough to tell low notes apart, and
// short enough for a beat to be seen.
constexpr double kLooked = 8192.0 / 48000.0; // seconds
// Nothing has come for so long that there is none.
constexpr double kGone = 0.25; // seconds

PhAudioServer *mixer() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

double secondsSince(int64_t &last) {
  const int64_t now = PhShowClock::now();
  return std::clamp(static_cast<double>(now - std::exchange(last, now)) * 1e-9,
                    0.0, 0.5);
}

} // namespace

std::string PhBusEar::nameOf(const std::string &bus) {
  return bus == Master ? std::string() : bus;
}

std::string PhBusEar::options() {
  std::string names = Master;
  if (const auto *audio = mixer())
    for (const std::string &name : audio->busNames())
      if (!name.empty() && name != Master)
        names += "\n" + name;
  return names;
}

bool PhBusEar::isThere(const std::string &bus) {
  if (bus == Master)
    return true;
  const auto *audio = mixer();
  if (!audio || bus.empty())
    return false;
  const auto names = audio->busNames();
  return std::ranges::find(names, bus) != names.end();
}

PhBusEar::PhBusEar() = default;
PhBusEar::~PhBusEar() { let(); }

int PhBusEar::sampleRate() const { return _tap ? _tap->sampleRate() : 0; }

bool PhBusEar::listen(const std::string &bus, std::vector<float> &sound,
                      int &channels) {
  auto *audio = mixer();
  if (!audio || bus.empty()) {
    let();
    return false;
  }
  if (!_tap || _bus != bus || _layout != audio->mixLayoutVersion()) {
    let();
    _bus = bus;
    _layout = audio->mixLayoutVersion();
    const std::string name = nameOf(bus);
    _tap = std::make_unique<PhAudioTap>(audio->sampleRate(),
                                        std::max(1, audio->busChannels(name)));
    audio->addTap(_tap.get(), name);
  }
  const auto width = static_cast<size_t>(_tap->channels());
  _read.resize(1024 * width);
  bool heard = false;
  for (int more = 0; more < 128; ++more) {
    const int got = _tap->read(_read.data(), 1024);
    if (got <= 0)
      break;
    heard = true;
    sound.insert(sound.end(), _read.begin(),
                 _read.begin() + static_cast<std::ptrdiff_t>(
                                     static_cast<size_t>(got) * width));
  }
  if (heard)
    channels = _tap->channels();
  return heard;
}

void PhBusEar::let() {
  if (!_tap)
    return;
  if (auto *audio = mixer())
    audio->removeTap(_tap.get());
  _tap.reset();
  ++_turn;
}

PhBusSpectrum::PhBusSpectrum() : _last(PhShowClock::now()) {}

bool PhBusSpectrum::listen(const Look &look) {
  const double passed = secondsSince(_last);
  std::vector<float> fresh;
  int width = _channels;
  const bool heard = _ear.listen(look.bus, fresh, width);
  if (_turn != _ear.turn() || width != _channels) {
    _turn = _ear.turn();
    _channels = width;
    _sound.clear();
  }
  _sound.insert(_sound.end(), fresh.begin(), fresh.end());
  const size_t most = static_cast<size_t>(kLooked * _ear.sampleRate()) *
                      static_cast<size_t>(_channels);
  if (_sound.size() > most)
    _sound.erase(_sound.begin(),
                 _sound.end() - static_cast<std::ptrdiff_t>(most));
  _quiet = heard ? 0.0 : _quiet + passed;
  _fallen += passed;
  if (_quiet > kGone)
    _sound.clear();

  const auto many = static_cast<size_t>(std::clamp(look.bands, 1, MostBands));
  std::vector<double> loud(many, 0.0);
  if (!_sound.empty() && (heard || _levels.size() != many))
    loud = _spectrum.measure(_sound, _channels, _ear.sampleRate(),
                             PhAudioSpectrum::edges(static_cast<int>(many),
                                                    look.lowest, look.highest));
  else if (!_sound.empty())
    return false; // the same sound as a moment ago
  bool isOther = false;
  if (_levels.size() != many) {
    _levels.assign(many, kSilence);
    isOther = true;
  }
  for (size_t i = 0; i < many; ++i) {
    const double decibels =
        std::max(kSilence, 20.0 * std::log10(std::max(loud[i], 1e-10)));
    const double level =
        std::max({decibels, _levels[i] - look.falls * _fallen, look.quietest});
    isOther = isOther || std::abs(level - _levels[i]) > 0.01;
    _levels[i] = level;
  }
  _fallen = 0.0;
  return isOther;
}

PhBusWave::PhBusWave() : _last(PhShowClock::now()) {}

size_t PhBusWave::frames(double seconds) const {
  return _ear.sampleRate() > 0
             ? static_cast<size_t>(std::clamp(
                   std::min(seconds, 1.0) * _ear.sampleRate(), 32.0, 96000.0))
             : 0;
}

bool PhBusWave::listen(const std::string &bus, double seconds) {
  const double passed = secondsSince(_last);
  std::vector<float> fresh;
  int channels = 1;
  const bool heard = _ear.listen(bus, fresh, channels);
  _quiet = heard ? 0.0 : _quiet + passed;
  const bool isOther = _turn != _ear.turn();
  if (isOther) {
    _turn = _ear.turn();
    _wave.clear();
  }
  const auto width = static_cast<size_t>(channels);
  for (size_t f = 0; f + width <= fresh.size(); f += width) {
    float sum = 0.0f;
    for (size_t c = 0; c < width; ++c)
      sum += fresh[f + c];
    _wave.push_back(sum / static_cast<float>(channels));
  }
  // Twice what is shown, for a crossing to be looked for.
  if (const size_t most = frames(seconds) * 2; _wave.size() > most)
    _wave.erase(_wave.begin(), _wave.end() - static_cast<std::ptrdiff_t>(most));
  return heard || isOther;
}

std::span<const float> PhBusWave::shown(double seconds) const {
  const size_t shown = std::min(frames(seconds), _wave.size() / 2);
  if (shown < 2)
    return {};
  size_t from = _wave.size() - shown;
  for (size_t i = from; i > 0; --i)
    if (_wave[i - 1] < 0.0f && _wave[i] >= 0.0f) {
      from = i;
      break;
    }
  return std::span(_wave).subspan(from, shown);
}
