#pragma once

#include "device/sensor/PhTrackedObjects.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// TUIO 1.1, by which touch frames, camera trackers and tables with markers
// tell what is on a surface: OSC over UDP, port 3333 as a rule. Of its profiles
// the flat ones are here: 2Dcur (fingers), 2Dobj (markers) and 2Dblb (whatever
// has a size). Sockets are somebody else's.
//
// Nothing says that something came or went, so that a lost packet does no
// harm: each bundle lists all that are there (alive), says where those that
// moved are (set), and ends with the frame's number (fseq).

inline constexpr int kPhTuioPort = 3333;

// Stored by name.
enum class PhTuioProfile : uint8_t { Cursors, Objects, Blobs };

// One thing on the surface, in the units of the protocol: positions and sizes
// are parts of the surface, 0 to 1 each way, from its top-left with y down.
struct PhTuioThing {
  int session = 0; // its own for as long as it is there
  int marker = 0;  // Objects: which marker it is
  PhVector2f position{0.0f, 0.0f};
  float angle = 0.0f; // Objects, Blobs: 0 to 2 pi, clockwise as one looks
  PhVector2f size{0.0f, 0.0f};     // Blobs: before it is turned by the angle
  float area = 0.0f;               // Blobs
  PhVector2f velocity{0.0f, 0.0f}; // surfaces a second
  float acceleration = 0.0f;
  float turning = 0.0f; // whole turns a second
  float turningAcceleration = 0.0f;
};

// The rectangle of a plane (x and z, metres) that a surface is: `min` is its
// top-left corner and `max` its bottom-right one, so with the two the other
// way round on an axis it is mirrored.
struct PH_API PhTuioArea {
  PhVector2f min{0.0f, 0.0f};
  PhVector2f max{1.0f, 1.0f};

  // Where on the surface a point of the plane is, 0 to 1 when it is on it;
  // nothing when the area has no size.
  std::optional<PhVector2f> surface(const PhVector3f &position) const;
  // Its place, size, speed and turn; the rest is as it is made.
  PhTrackedObject object(const PhTuioThing &thing) const;
  // The other way round. The marker is its label's number, 0 without one.
  // Nothing for what is not on the surface.
  std::optional<PhTuioThing> thing(const PhTrackedObject &object) const;
};

// Puts together what one or more trackers send. Not thread-safe.
class PH_API PhTuioReader {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  struct Thing : PhTuioThing {
    int id = 0; // its own among all trackers', never used again
    int64_t firstNs = 0;
  };
  // Which of the two lists may be another now.
  struct News {
    bool touches = false;
    bool markers = false;
  };

  PhTuioReader();
  ~PhTuioReader();

  // Forgets everything but what was set.
  void reset();
  // Whom to follow: "name@address" as a tracker calls itself, or either half
  // of it; empty is everybody. One not followed any more is forgotten.
  void setSource(const std::string &source);

  // A packet from the address `from`. One that is not TUIO is no news.
  News take(std::string_view packet, const std::string &from, int64_t nowNs);
  // Forgets the trackers not heard for so long, with all they had there.
  News expire(int64_t nowNs, int64_t quietNs);

  // Fingers and blobs. A tracker that tells of one thing as both, under one
  // session, has it here once, with the size of the blob.
  std::vector<Thing> touches(int64_t nowNs) const;
  std::vector<Thing> markers(int64_t nowNs) const;

  // Who is followed, and who else was heard: "name@address", or the address of
  // one that gives no name.
  std::vector<std::string> sources() const;
  std::vector<std::string> others() const;
};

// Makes what a tracker sends, in one profile. Not thread-safe.
class PH_API PhTuioWriter {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `source` is "name@address", or a name; empty sends none. The first frame's
  // number is the one after `sequence`: a writer that takes over from another
  // goes on from its last, or a reader would take what it says for late.
  explicit PhTuioWriter(PhTuioProfile profile, std::string source = {},
                        int sequence = 0);
  ~PhTuioWriter();

  int sequence() const; // the last frame's

  // All that is there now, as the packets of one frame: more than one when
  // `largest` bytes do not hold it (larger ones with hundreds of things, whose
  // numbers alone fill one). The accelerations and the turning are
  // worked out from the frame before.
  std::vector<std::string> frame(std::span<const PhTuioThing> things,
                                 int64_t nowNs, size_t largest = 1400);
};
