#pragma once

#include <core/PhOutlines.hpp>
#include <math/PhVector.hpp>

#include <span>
#include <vector>

// A way for a beam, wherever its places are.
struct PhLaserWay {
  std::vector<PhVector2f> points;
  // From the last point back to the first, which is not there twice.
  bool closed = false;
};

// What is filled, as few ways as show it: a part that looks like a thick line,
// such as a letter, as the line along its middle, and any other as the lines
// around it. The outlines are clean, as PhOutlines::enclosed leaves them. Of a
// letter one knows that it is made of lines, however thick and thin they are.
std::vector<PhLaserWay>
phLaserMiddle(std::span<const PhOutlines::Outline> outlines,
              bool areLetter = false);
