#pragma once

#include "PhLaserLines.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The frames of a file in the ILDA Image Data Transfer Format (revision 011),
// which laser programs exchange pictures and animations in: .ild. How fast they
// follow one another it does not say.
struct PhIldaFile {
  // The light is that of the way to it from the point before.
  struct Point {
    int16_t x = 0, y = 0; // as far as a projector goes, Y up
    uint8_t r = 0, g = 0, b = 0;
    bool isLit() const { return r > 0 || g > 0 || b > 0; }
    bool isAt(const Point &other) const { return x == other.x && y == other.y; }
  };
  struct Frame {
    uint8_t projector = 0; // whose it is: a show may have several
    size_t first = 0, count = 0;
  };
  std::vector<Point> points; // of all of them
  std::vector<Frame> frames; // as they are in the file

  // Which projectors there are frames for, the lowest first.
  std::vector<int> projectors() const;
  // Which of the frames are for one.
  std::vector<size_t> framesOf(int projector) const;

  // What the beam draws, without its waits and with no more points than it
  // takes: how a projector goes along it is for phLaserPlan() to say, and not
  // for the one the file was made with.
  PhLaserLines lines(size_t frame) const;
};

struct PhIldaRead {
  std::shared_ptr<const PhIldaFile> file; // null where it is none
  std::string why;                        // it is null
  std::string leftOut;                    // of one that was read; may be empty
};
PhIldaRead phReadIlda(std::string_view bytes);
