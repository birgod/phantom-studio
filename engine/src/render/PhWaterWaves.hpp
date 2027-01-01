#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;

// The waves a wind makes on wide water, as they are at any moment: they come of
// the time alone, so there is nothing to work out in between. How much of them
// has which length and goes which way is what was measured at sea (JONSWAP,
// with Kitaigorodskii's for water that is not deep). In metres, y upwards.
class PH_API PhWaterWaves {
public:
  static constexpr uint32_t Cells = 256; // along each side of a tile
  static constexpr size_t Tiles = 3;

  struct Settings {
    float wind = 2.0f;       // metres a second; 0 for still water
    float direction = 0.0f;  // degrees from along x towards z: where it blows
    float reach = 1000.0f;   // metres it has blown over water before
    float height = 1.0f;     // times what that makes
    float choppiness = 1.0f; // how pointed the crests are
    float depth = 50.0f;     // metres of water
    float foam = 0.5f;       // 0 none, 1 on every steep crest
    float foamLife = 3.0f;   // seconds
    float loop = 0.0f;       // seconds after which it repeats; 0 never
    uint32_t seed = 1;
    bool operator==(const Settings &) const = default;
  };

  PhWaterWaves();
  ~PhWaterWaves();
  PhWaterWaves(const PhWaterWaves &) = delete;
  PhWaterWaves &operator=(const PhWaterWaves &) = delete;

  void setSettings(const Settings &settings);
  const Settings &settings() const { return _settings; }
  // There are any to speak of.
  bool isAny() const;
  // As they are `seconds` after the start. Outside any pass. False when the GPU
  // would not. Again for the same moment it costs nothing.
  bool prepare(PhGpuCommandBuffer &commands, double seconds);

  // The sides of the tiles, in metres: each is repeated over the water, and
  // their sum is what there is.
  std::array<float, Tiles> sides() const;
  // How far the water is moved along x, up and along z; null before prepare().
  PhGpuTexture *shape(size_t tile) const { return _shapes[tile].get(); }
  // How steep it is along x and z, the square of that, and the foam.
  PhGpuTexture *slope(size_t tile) const { return _slopes[tile].get(); }

  // How high it stands at a place that much after the start, by the strongest
  // of the waves alone: for what floats on it. No GPU is needed.
  float heightAt(const PhVector2f &at, double seconds) const;
  // From the lowest trough to the highest crest of an hour, or about that.
  float mostHeight() const;

  void release();

private:
  struct Wave {
    float x, z;   // radians a metre
    float pace;   // radians a second
    float re, im; // at the start
  };
  void draw() const;

  Settings _settings;
  // By `_settings`; made when it is first asked for.
  mutable bool _isDrawn = false;
  mutable std::vector<std::array<float, 4>> _starts;
  mutable std::vector<Wave> _strongest;
  mutable float _deviation = 0.0f; // of the height
  // Of how much the water is drawn together by the waves of each tile.
  mutable std::array<float, Tiles> _drawnTogether{};

  std::array<std::unique_ptr<PhGpuTexture>, Tiles> _shapes, _slopes;
  struct Buffers;
  std::unique_ptr<Buffers> _buffers;
  double _shown = -1.0;
  bool _isUploaded = false;
};
