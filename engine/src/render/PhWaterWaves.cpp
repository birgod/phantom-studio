#include "render/PhWaterWaves.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhWaterStages.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kGravity = 9.81;
// A tile holds at least so many waves along its side of the longest it has.
constexpr double kLeastWaves = 4.0;
constexpr int kMostWaves = int(PhWaterWaves::Cells) / 2 - 8;
constexpr size_t kStrongest = 96;

// water_waves.comp.hlsl's.
struct GoUniform {
  float sides[3];
  float now;
  float choppy;
  float height;
  float depth;
  float loop;
};
struct SumUniform {
  uint32_t isAcross;
  uint32_t unused[3] = {};
};
struct ShowUniform {
  uint32_t tile;
  float crest;
  float foamKept;
  float breaks;
};

// As water.hlsli has it.
double paceOf(double along, double depth) {
  return std::sqrt((kGravity * along + 7.4e-5 * along * along * along) *
                   std::tanh(std::min(along * depth, 20.0)));
}
double paceIn(double along, const PhWaterWaves::Settings &settings) {
  const double pace = paceOf(along, settings.depth);
  if (!(settings.loop > 0.0f))
    return pace;
  const double turn = 2.0 * kPi / settings.loop;
  return std::max(std::round(pace / turn), 1.0) * turn;
}

// The wind's sea: how much of it there is by radians a second.
struct Sea {
  double peak = 1.0;
  double amount = 0.0;
  double wind;
  double depth;

  explicit Sea(const PhWaterWaves::Settings &settings)
      : wind(std::max(double(settings.wind), 1e-3)),
        depth(std::max(double(settings.depth), 1e-2)) {
    // It grows no more once the waves are as fast as the wind.
    const double reach =
        std::clamp(double(settings.reach) * kGravity / (wind * wind), 1.0, 2e4);
    peak = 22.0 * kGravity / wind * std::cbrt(1.0 / reach);
    amount = 0.076 * std::pow(reach, -0.22);
  }
  double at(double pace) const {
    const double by = pace / peak;
    const double wide = by <= 1.0 ? 0.07 : 0.09;
    const double off = (by - 1.0) / wide;
    const double tail = std::pow(by, -4.0);
    double sum = amount * kGravity * kGravity / std::pow(pace, 5.0) *
                 std::exp(-1.25 * tail) *
                 std::pow(3.3, std::exp(-0.5 * off * off));
    const double shallow = pace * std::sqrt(depth / kGravity);
    if (shallow < 1.0)
      sum *= 0.5 * shallow * shallow;
    else if (shallow < 2.0)
      sum *= 1.0 - 0.5 * (2.0 - shallow) * (2.0 - shallow);
    return sum;
  }
  // How much of it goes `off` radians from where the wind blows (Mitsuyasu):
  // the long waves with it, the short ones about anywhere.
  double going(double pace, double off) const {
    const double by = pace / peak;
    const double narrow =
        std::max(9.77 * std::pow(by, by <= 1.0 ? 4.06 : -2.34), 0.6);
    const double most =
        std::exp(std::lgamma(narrow + 1.0) - std::lgamma(narrow + 0.5)) /
        (2.0 * std::sqrt(kPi));
    return most * std::pow(std::abs(std::cos(0.5 * off)), 2.0 * narrow);
  }
};

// How much of the sea is white: by the wind as was measured (Monahan and
// O'Muircheartaigh, 1980) with the foam at a half, and an eighth of it or eight
// times as much at its ends.
double whiteOf(const PhWaterWaves::Settings &settings) {
  if (!(settings.foam > 0.0f))
    return 0.0;
  return std::min(3.84e-6 * std::pow(double(settings.wind), 3.41) *
                      std::exp2((std::min(settings.foam, 1.0f) - 0.5) * 6.0),
                  0.6);
}
// How many times its deviation a bell curve is above for that part of it.
double rarityOf(double part) {
  double low = 0.0, high = 12.0;
  for (int i = 0; i < 40; ++i) {
    const double middle = 0.5 * (low + high);
    (0.5 * std::erfc(middle / std::numbers::sqrt2) > part ? low : high) =
        middle;
  }
  return high;
}

// Two numbers of a bell curve that follow from where the wave is and the seed.
std::array<double, 2> chanceOf(uint64_t number, uint32_t seed) {
  uint64_t state = number * 0x9e3779b97f4a7c15u + (uint64_t{seed} << 32);
  const auto next = [&state] {
    state += 0x9e3779b97f4a7c15u;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
  };
  const double far = std::sqrt(-2.0 * std::log(1.0 - next()));
  const double turn = 2.0 * kPi * next();
  return {far * std::cos(turn), far * std::sin(turn)};
}

} // namespace

struct PhWaterWaves::Buffers {
  std::unique_ptr<PhGpuBuffer> starts, sums, foams;
};

PhWaterWaves::PhWaterWaves() = default;
PhWaterWaves::~PhWaterWaves() = default;

void PhWaterWaves::setSettings(const Settings &settings) {
  if (settings == _settings)
    return;
  Settings same = settings;
  // Of these the waves at the start know nothing.
  same.height = _settings.height;
  same.choppiness = _settings.choppiness;
  same.foam = _settings.foam;
  same.foamLife = _settings.foamLife;
  if (same != _settings)
    _isDrawn = _isUploaded = false;
  _settings = settings;
  _shown = -1.0;
}

bool PhWaterWaves::isAny() const {
  return _settings.wind > 0.05f && _settings.height > 0.0f;
}

std::array<float, PhWaterWaves::Tiles> PhWaterWaves::sides() const {
  const double peak = Sea(_settings).peak;
  const double longest = 2.0 * kPi * kGravity / (peak * peak);
  // No side is a whole number of times another.
  const double side = std::clamp(5.0 * longest, 40.0, 2000.0);
  return {float(side), float(side / 7.31), float(side / 61.7)};
}

void PhWaterWaves::draw() const {
  if (std::exchange(_isDrawn, true))
    return;
  _starts.assign(size_t{Tiles} * Cells * Cells, {});
  _strongest.clear();
  const Sea sea(_settings);
  const auto tiles = sides();
  const double blows = _settings.direction * kPi / 180.0;
  double variance = 0.0;
  const auto placeOf = [](size_t tile, int x, int z) {
    const auto wrapped = [](int at) {
      return size_t(at < 0 ? at + int(Cells) : at);
    };
    return (tile * Cells + wrapped(z)) * Cells + wrapped(x);
  };
  for (size_t tile = 0; tile < Tiles; ++tile) {
    double together = 0.0;
    const double each = 2.0 * kPi / tiles[tile];
    // The lengths are shared out among the tiles.
    const double least = tile == 0 ? 0.0 : kLeastWaves * each;
    const double most = tile + 1 < Tiles
                            ? kLeastWaves * 2.0 * kPi / tiles[tile + 1]
                            : kMostWaves * each;
    const int far = std::min(int(std::ceil(most / each)), kMostWaves);
    for (int z = -far; z <= far; ++z)
      for (int x = -far; x <= far; ++x) {
        const double kx = x * each, kz = z * each;
        const double along = std::hypot(kx, kz);
        if (along < std::max(least, 1e-9) || along >= most)
          continue;
        const double pace = paceOf(along, sea.depth);
        const double nudge = 1e-3 * along;
        const double spread = (paceOf(along + nudge, sea.depth) -
                               paceOf(along - nudge, sea.depth)) /
                              (2.0 * nudge);
        const double energy = sea.at(pace) *
                              sea.going(pace, std::atan2(kz, kx) - blows) *
                              spread / along * each * each;
        if (!(energy > 0.0))
          continue;
        variance += energy;
        together += energy * along * along;
        const size_t at = placeOf(tile, x, z);
        const auto chance = chanceOf(at, _settings.seed);
        const double size = 0.5 * std::sqrt(energy);
        const auto re = float(chance[0] * size), im = float(chance[1] * size);
        _starts[at][0] = re;
        _starts[at][1] = im;
        // And conjugate for the one the other way.
        const size_t other = placeOf(tile, -x, -z);
        _starts[other][2] = re;
        _starts[other][3] = -im;
        _strongest.push_back(
            {float(kx), float(kz), float(paceIn(along, _settings)), re, im});
      }
    _drawnTogether[tile] = float(std::sqrt(together));
  }
  const size_t count = std::min(kStrongest, _strongest.size());
  std::partial_sort(_strongest.begin(), _strongest.begin() + ptrdiff_t(count),
                    _strongest.end(), [](const Wave &a, const Wave &b) {
                      return std::hypot(a.re, a.im) > std::hypot(b.re, b.im);
                    });
  _strongest.resize(count);
  _strongest.shrink_to_fit();
  _deviation = float(std::sqrt(variance));
}

float PhWaterWaves::heightAt(const PhVector2f &at, double seconds) const {
  if (!isAny())
    return 0.0f;
  draw();
  double sum = 0.0;
  for (const Wave &wave : _strongest) {
    const double turn = double(wave.x) * at.x() + double(wave.z) * at.y() -
                        double(wave.pace) * seconds;
    sum += wave.re * std::cos(turn) - wave.im * std::sin(turn);
  }
  return float(2.0 * sum) * _settings.height;
}

float PhWaterWaves::mostHeight() const {
  if (!isAny())
    return 0.0f;
  draw();
  return 8.0f * _deviation * _settings.height;
}

bool PhWaterWaves::prepare(PhGpuCommandBuffer &commands, double seconds) {
  if (!isAny())
    return false;
  if (seconds == _shown && _slopes.back())
    return true;
  const PhWaterStages *stages = PhWaterStages::get();
  PhGpuDevice *device = PhWaterStages::device();
  if (!stages || !device)
    return false;
  constexpr size_t kPlaces = size_t{Tiles} * Cells * Cells;
  if (!_buffers) {
    auto made = std::make_unique<Buffers>();
    const auto make = [&](size_t each) {
      return PhWaterStages::newBuffer(*device, kPlaces * each,
                                      PhGpuBufferType::Storage);
    };
    made->starts = make(16);
    made->sums = make(32);
    made->foams = make(4);
    if (!made->starts || !made->sums || !made->foams)
      return false;
    _buffers = std::move(made);
    _isUploaded = false;
    _shown = -1.0;
  }
  for (size_t i = 0; i < Tiles; ++i)
    for (auto *texture : {&_shapes[i], &_slopes[i]})
      if (!*texture &&
          !(*texture = PhWaterStages::newTexture(*device, Cells, Cells)))
        return false;
  draw();
  if (!_isUploaded && !_buffers->starts->update(PhByteArray(
                          reinterpret_cast<const uint8_t *>(_starts.data()),
                          _starts.size() * sizeof(_starts[0]))))
    return false;
  _isUploaded = true;

  const auto tiles = sides();
  const auto run = [&](PhWaterStages::Stage stage,
                       std::initializer_list<PhGpuStorageTextureTarget> shown,
                       std::initializer_list<PhGpuBuffer *> written,
                       PhGpuBuffer *read, const PhByteArray &uniform,
                       uint32_t x, uint32_t y, uint32_t z = 1) {
    if (!commands.beginComputePass(std::span(shown.begin(), shown.size()),
                                   std::span(written.begin(), written.size()),
                                   true))
      return false;
    commands.bindComputePipeline((*stages)[stage]);
    if (read) {
      PhGpuBuffer *const buffers[] = {read};
      commands.bindComputeStorageBuffers(0, buffers);
    }
    commands.pushComputeUniformData(0, uniform);
    commands.dispatch(x, y, z);
    commands.endComputePass();
    return true;
  };
  constexpr uint32_t kGroups = Cells / PhWaterStages::Square;
  constexpr auto kTiles = uint32_t(Tiles);
  GoUniform go{{tiles[0], tiles[1], tiles[2]},
               float(seconds),
               _settings.choppiness,
               _settings.height,
               _settings.depth,
               _settings.loop};
  PhGpuBuffer *const sums = _buffers->sums.get();
  if (!run(PhWaterStages::WavesGo, {}, {sums}, _buffers->starts.get(),
           PhWaterStages::bytesOf(go), kGroups, kGroups, kTiles) ||
      !run(PhWaterStages::WavesSum, {}, {sums}, nullptr,
           PhWaterStages::bytesOf(SumUniform{0}), Cells, kTiles) ||
      !run(PhWaterStages::WavesSum, {}, {sums}, nullptr,
           PhWaterStages::bytesOf(SumUniform{1}), Cells, kTiles))
    return false;
  // Foam stays behind for a while, unless time went back.
  const double passed = seconds - _shown;
  const bool goesOn = _shown >= 0.0 && passed >= 0.0 && passed < 1.0;
  const float kept =
      goesOn ? float(std::exp(-passed / std::max(_settings.foamLife, 0.01f)))
             : 0.0f;
  // The water breaks where the waves draw it together the most: in each tile
  // where that is so rare that as much is white as should be.
  const double rare = rarityOf(whiteOf(_settings) / 2.0);
  for (uint32_t tile = 0; tile < Tiles; ++tile) {
    const float usual =
        _drawnTogether[tile] * _settings.choppiness * _settings.height;
    const ShowUniform show{tile,
                           usual > 0.0f ? 1.0f - float(rare) * usual : -100.0f,
                           kept, 2.0f / std::max(usual, 1e-6f)};
    if (!run(PhWaterStages::WavesShow,
             {{_shapes[tile].get()}, {_slopes[tile].get()}},
             {_buffers->foams.get()}, sums, PhWaterStages::bytesOf(show),
             kGroups, kGroups))
      return false;
    commands.generateMipmaps(*_shapes[tile]);
    commands.generateMipmaps(*_slopes[tile]);
  }
  _shown = seconds;
  return true;
}

void PhWaterWaves::release() {
  _buffers.reset();
  _shapes = {};
  _slopes = {};
  _shown = -1.0;
  _isUploaded = false;
}
