#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// Where a crowd can walk, seen from above: how high the ground is, what is in
// the way, and the way round that to a place, worked out once for everybody
// who goes there. In the world, metres; the ground is x and z.
//
// ⚠️ One floor: where there are several over each other the highest is it.
class PH_API PhWalkGround {
public:
  struct Triangle {
    PhVector3f a, b, c;
  };
  struct Settings {
    // Of who walks: nothing is nearer to where they can be.
    float radius = 0.3f;
    // What is over the floor by more than `step` and less than `height` is in
    // the way; a ledge higher than `step` is not climbed.
    float step = 0.4f;
    float height = 1.8f;
    float slope = 45.0f; // degrees; what is steeper is in the way
  };
  // Cells along the longer side, at most.
  static constexpr int MostCells = 256;

  // Of a floor, off which nobody goes. Without one it is flat at the height of
  // `from`, as far as from it to `to` and a little further.
  PhWalkGround(std::span<const Triangle> floor,
               std::span<const Triangle> obstacles, const PhVector3f &from,
               const PhVector3f &to, const Settings &settings);

  float heightAt(float x, float z) const;
  // How far it is to what is in the way, in metres; only so far as counts for
  // somebody who walks by.
  float clearance(const PhVector2f &at) const;
  // The way from what is in the way; zero where nothing is near.
  PhVector2f away(const PhVector2f &at) const;
  bool isFree(const PhVector2f &at) const { return isFree(cellAt(at)); }
  // The nearest place where somebody can be; none where nobody can anywhere.
  std::optional<PhVector2f> nearestFree(const PhVector2f &at) const;
  size_t freeCells() const { return _free.size(); }
  // One of them, by its number.
  PhVector2f freePlace(size_t i) const { return centre(_free[i]); }

  // The way to one place from everywhere.
  class PH_API Way {
  public:
    // In which direction, a length of 1; zero where it cannot be reached from.
    PhVector2f from(const PhVector2f &at) const;
    // How far it is, round what is in the way; infinite where there is none.
    float distance(const PhVector2f &at) const;
    const PhVector2f &goal() const { return _goal; }

  private:
    friend class PhWalkGround;
    const PhWalkGround *_ground = nullptr;
    PhVector2f _goal{0.0f, 0.0f};
    std::vector<float> _far; // by the cells
  };
  // ⚠️ Good as long as this ground is.
  std::shared_ptr<const Way> wayTo(const PhVector2f &goal) const;

  int width() const { return _width; }
  int depth() const { return _depth; }
  float cell() const { return _cell; }

private:
  int cellAt(const PhVector2f &at) const; // the nearest one
  PhVector2f centre(int cell) const;
  bool isFree(int cell) const { return _clear[cell] >= _settings.radius; }
  // Whether one goes from a cell to the next to it.
  bool isJoined(int from, int to) const;

  Settings _settings;
  int _width = 0, _depth = 0;
  float _cell = 0.25f;
  PhVector2f _origin{0.0f, 0.0f}; // the first cell's corner
  std::vector<float> _heights;
  std::vector<float> _clear;
  std::vector<int> _free;
};
