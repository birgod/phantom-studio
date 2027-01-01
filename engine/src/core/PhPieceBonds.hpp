#pragma once

#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <span>
#include <vector>

// What holds the pieces of a broken thing together: a bond wherever two of them
// touch, which goes when it has to take more than it can.
class PH_API PhPieceBonds {
public:
  // The surface of a piece, three corners for each triangle, clockwise as seen
  // from where it faces. All pieces are in one frame.
  struct PH_API Piece {
    std::vector<PhVector3f> corners;

    PhAABB bounds() const;
    // What it holds, and the middle of that; of one that is open, its box.
    float volume(PhVector3f &middle) const;
    // To the nearest place on it.
    float distance(const PhVector3f &at) const;
  };
  struct Bond {
    uint32_t one = 0, two = 0; // one < two
    bool operator==(const Bond &) const = default;
  };
  struct Blow {
    uint32_t piece = 0;
    float impulse = 0.0f; // N s
  };

  PhPieceBonds() = default;
  // Between those with faces that look at each other from no farther than
  // `within`.
  PhPieceBonds(std::span<const Piece> pieces, float within);

  std::span<const Bond> bonds() const { return _bonds; }

  // Each blow is felt by the bonds of the piece it is on, and by those farther
  // off by `spread` of that from one piece to the next. Those that have to take
  // more than `strength` go; true when any did.
  bool strike(std::span<const Blow> blows, float strength, float spread);
  void clear() { _bonds.clear(); }
  // One piece, from all others.
  void cutOff(uint32_t piece);

  // Of `pieces`, those that hang together: each in one list, in their order.
  std::vector<std::vector<uint32_t>>
  lumps(std::span<const uint32_t> pieces) const;

private:
  std::vector<Bond> _bonds;
};
