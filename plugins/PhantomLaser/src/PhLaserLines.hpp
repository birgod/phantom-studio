#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include "PhLaserMiddle.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

class PhDrawing;
struct PhFontChoice;
class PhVectorPicture;

// A line for a beam to follow. Its places are in a square from (-1, -1) at the
// bottom left to (1, 1) at the top right, all that a projector reaches; what is
// outside of it is cut off later. One of a single point is a dot.
struct PhLaserLine {
  std::vector<PhVector2f> points;
  // As light, black where there is none: one for each point, between which they
  // go from one to the next, or a single one for all.
  std::vector<PhColor> colors;
  // From the last point back to the first, which is not there twice.
  bool closed = false;

  const PhColor &colorAt(size_t point) const {
    return colors.size() == 1 ? colors.front() : colors[point];
  }
};
using PhLaserLines = std::vector<PhLaserLine>;

// The ways that show letters (PhFontFace::keyOf), in the units of their fonts,
// for whoever draws them again and again.
using PhLaserLetters = std::unordered_map<uint64_t, std::vector<PhLaserWay>>;

// What is drawn as lines: a beam has one width and fills nothing. So a line is
// the way it goes, and all that is filled the line around it, letters as well.
// Nothing hides what is under it. `size` is that of the drawing, whose longer
// side goes across the whole square. Without a font that is ready there are no
// texts. Given `middles`, which are those of that font and are added to,
// letters are the lines along their middle.
PhLaserLines phLaserLinesOf(const PhDrawing &drawing, const PhVector2f &size,
                            const PhFontChoice &font,
                            PhLaserLetters *middles = nullptr);

// The whole square with its middle, a circle and an arrow that points up: on a
// wall one sees by them whether it lies there as it should.
PhLaserLines phLaserFrame();

// The lines around the shapes of an SVG, all of it as large as the square has
// room for. Or, `asMiddle`, its lines as they go, and what else looks like a
// thick line as its middle.
PhLaserLines phLaserLinesOf(const PhVectorPicture &picture,
                            bool asMiddle = false);
