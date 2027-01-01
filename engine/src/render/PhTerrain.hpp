#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Ground: a grid of points that go up and down alone, as a flat one was before.
// It is a geometry like any other, so whatever is done to points is done to it
// as well; here is what needs to know how they lie to each other.
//
// Lengths are metres. Work that takes long is shared among threads, and comes
// out the same however many there are.
namespace PhTerrain {

struct PH_API Ground {
  int columns = 0; // points along x, two at least, and along z
  int rows = 0;
  PhVector2f first{0.0f, 0.0f}; // x and z of the first of them
  PhVector2f step{1.0f, 1.0f};  // from one to the next
  std::vector<float> heights;   // x runs fastest

  size_t count() const { return heights.size(); }
  size_t index(int x, int z) const {
    return size_t(z) * size_t(columns) + size_t(x);
  }
  // The place of a point among them, whole ones and between.
  PhVector2f placeOf(float x, float z) const {
    return {(x - first.x()) / step.x(), (z - first.y()) / step.y()};
  }
};

// Its points as ground; nothing where they are no even grid seen from above.
PH_API std::optional<Ground> read(const PhGeometry &geometry);
// The same with these heights, smooth.
PH_API PhGeometry::Ref write(const PhGeometry::Ref &of, const Ground &ground);

// ── What it is like ──────────────────────────────────────────────────────────

struct PH_API Look {
  std::vector<float> slope;  // degrees
  std::vector<float> hollow; // 1 in a gully, -1 on a ridge, 0 on a plain
  std::vector<float> flow;   // 0 to 1: how much water comes by
};
// `reach`: how far around a hollow is looked for.
PH_API Look look(const Ground &ground, float reach);

// ── What is done to it ───────────────────────────────────────────────────────
// `much` is how much of it each point gets, or none for all of it.

enum class Rough : uint8_t {
  Hills,
  Ridges,
  Billows,
};
struct PH_API Noise {
  Rough kind = Rough::Hills;
  float height = 20.0f;   // from the lowest to the highest, about
  float size = 100.0f;    // of the largest hills
  int detail = 7;         // layers, each half as large as the one before
  float roughness = 0.5f; // how high each is, of the one before
  float warp = 0.0f;      // how far they are pulled about, of their size
  PhVector2f offset{0.0f, 0.0f};
  uint32_t seed = 0;
};
PH_API void addNoise(Ground &ground, const Noise &noise,
                     std::span<const float> much);

struct PH_API Terraces {
  float step = 5.0f;
  float sharpness = 0.7f; // 0 leaves it, 1 is walls
  float offset = 0.0f;
};
PH_API void terrace(Ground &ground, const Terraces &terraces,
                    std::span<const float> much);

enum class Fit : uint8_t {
  Level, // as high as the shape
  Raise, // at least
  Lower, // at most
};
struct PH_API Fitting {
  Fit way = Fit::Level;
  float width = 4.0f; // of a line, and round a point by itself
  float blend = 6.0f; // beyond it, back to the ground there was
  float offset = 0.0f;
};
// To what is over or under it: a road's line, the floor of a house.
PH_API void fit(Ground &ground, const PhGeometry &shape, const Fitting &how,
                std::span<const float> much);

struct PH_API Slump {
  float angle = 35.0f; // degrees it can be steep
  int passes = 50;
};
// What is steeper slides down until it no longer is, or the passes are over.
PH_API void slump(Ground &ground, const Slump &slump,
                  std::span<const float> much);

struct PH_API Rain {
  float amount = 1.0f;   // drops on each point, about
  float strength = 0.5f; // how fast they wear it, 0 to 1
  float carries = 0.5f;  // how much one holds, 0 to 1: more cuts deeper
  float settles = 0.3f;  // how fast it lets go of that, 0 to 1
  float angle = 40.0f;   // degrees that what they leave can be steep
  uint32_t seed = 0;
};
// Rain runs down, wears it where it runs fast and leaves that where it is slow:
// first the large valleys, on a coarser ground, then the small ones.
PH_API void erode(Ground &ground, const Rain &rain,
                  std::span<const float> much);

} // namespace PhTerrain
