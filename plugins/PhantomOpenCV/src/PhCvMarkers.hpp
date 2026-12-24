#pragma once

#include <device/sensor/PhTrackedObjects.hpp>
#include <math/PhVector.hpp>
#include "PhCvPresence.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class PhImage;
struct PhImagePainter;

// Black and white squares with a number in them, for a camera to find: which
// squares, and how many numbers there are. The values are OpenCV's own, the
// names are what is stored.
enum class PhCvMarkerSet : uint8_t {
  Aruco4x4_50,
  Aruco4x4_100,
  Aruco4x4_250,
  Aruco4x4_1000,
  Aruco5x5_50,
  Aruco5x5_100,
  Aruco5x5_250,
  Aruco5x5_1000,
  Aruco6x6_50,
  Aruco6x6_100,
  Aruco6x6_250,
  Aruco6x6_1000,
  Aruco7x7_50,
  Aruco7x7_100,
  Aruco7x7_250,
  Aruco7x7_1000,
  ArucoOriginal,
  AprilTag16h5,
  AprilTag25h9,
  AprilTag36h10,
  AprilTag36h11,
  ArucoMip36h12,
};

// Four corners in a picture: as the thing is printed, from its top left on,
// clockwise. Pixels, their centres at whole coordinates.
struct PhCvQuad {
  std::array<PhVector2f, 4> corners;

  // Where its diagonals cross, which is its middle however it is tilted.
  PhVector2f centre() const;
  // The mean length of its sides.
  float size() const;
  // How far it is turned clockwise, in degrees, -180 to 180.
  float turn() const;
  // Its outline onto a picture, the top edge red.
  void paint(const PhImagePainter &painter) const;
};

struct PhCvMarker {
  int id = 0;
  PhCvQuad quad;
};

// The numbers a set has: 0 to one less than this.
int phCvMarkersIn(PhCvMarkerSet set);

// The markers of a set in a picture, by id, the largest first where one is
// there twice. `inverted`: those printed white on black too. None in a picture
// that cannot be read.
std::vector<PhCvMarker> phCvFindMarkers(const PhImage &picture,
                                        PhCvMarkerSet set, bool inverted);

// A marker as it is printed (RGBA8), each of its squares `pixels` wide, with
// `margin` white squares round it: without any it is not found on a dark
// ground. Null for an id the set does not have.
std::shared_ptr<PhImage> phCvMarkerImage(PhCvMarkerSet set, int id, int pixels,
                                         int margin);

// The markers as things that are followed (PhObjectFrame), each with its own id
// and in the picture's pixels: x across, y as its z. Of two with one id, the
// larger. One that is not seen stays where it was until it has gone.
class PhCvMarkerTracks {
private:
  struct Track {
    PhTrackedObject object;
    int64_t firstNs = 0;
    int64_t lastNs = 0;
    int64_t movedNs = 0;
  };
  std::map<int, Track> _tracks;
  PhCvPresence<int> _presence;
  uint64_t _sequence = 0;

public:
  void see(std::span<const PhCvMarker> markers, int64_t timeNs);
  // True when something has gone.
  bool expire(int64_t timeNs, int64_t graceNs);
  std::shared_ptr<PhObjectFrame> frame(int64_t timeNs);
  std::optional<std::pair<int, bool>> takeNews();
  bool isBusy() const { return _presence.isBusy(); }
  void clear();
};
