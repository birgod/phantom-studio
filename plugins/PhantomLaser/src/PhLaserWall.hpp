#pragma once

#include <math/PhVector.hpp>
#include "PhLaserLines.hpp"

#include <vector>

// A wall that is not flat: how far what is to be seen at some places has to be
// moved to be seen there. The places are a grid over the square between the
// corners, from (-1, -1) at the bottom left to (1, 1) at the top right, and
// what lies between them is moved by what its neighbours are.
struct PhLaserWall {
  static constexpr int Most = 17; // in a row or a column

  int columns = 3, rows = 3;
  // Of each place, the top row first and each row from the left.
  std::vector<PhVector2f> moves{9, PhVector2f{0.0f, 0.0f}};
  // Round between the places, as a column or a dome is. Otherwise what is
  // straight has its bends at the lines of the grid, as in a corner of a room.
  bool isRound = true;

  bool isFlat() const;
  // With as many moves as there are places, each of them no further than half
  // of the square.
  PhLaserWall mended() const;
  // Of the same shape, as far as the other places can tell it.
  PhLaserWall withGrid(int columns, int rows) const;

  // Where a place of the grid is before it is moved.
  PhVector2f placeOf(int column, int row) const;
  PhVector2f moveOf(int column, int row) const;
  // Where to draw for something to be seen at `place`. Outside of the square
  // all is moved as at its edge.
  PhVector2f operator()(const PhVector2f &place) const;
  // Where to divide what goes straight from `a` to `b` for its pieces to follow
  // the wall: parts of the way, the last of them 1.
  void divide(std::vector<float> &out, const PhVector2f &a,
              const PhVector2f &b) const;

  bool operator==(const PhLaserWall &) const = default;
};

// The lines of the grid, all across the square, with a ring around one of its
// places: on the wall they are to become straight and evenly far apart.
PhLaserLines phLaserGrid(const PhLaserWall &wall, int column, int row);
