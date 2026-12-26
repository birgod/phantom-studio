#pragma once

#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// RTTrPM, the Real-Time Tracking Protocol for motion that BlackTrax sends
// (rttrp.github.io/RTTrP-Wiki, version 2.4.2). A datagram is a header and
// modules, each with its type and its size, in one another; one nobody knows is
// stepped over. The header's first two numbers say which way round the whole
// numbers and the fractions after it are written, each for itself.
//
// Neither the unit nor the axes are part of the protocol: they are as the
// system that sends was set (PhRttrpmSpace).

inline constexpr int kPhRttrpmPort = 24002;

// One point of a trackable: a light on a beacon.
struct PhRttrpmPoint {
  int index = 0; // BlackTrax counts from 1
  std::optional<PhVector3d> position;
  std::optional<PhVector3d> velocity;
  std::optional<int> latencyMs;
};

// What one datagram says of a trackable: what the system was set to send.
struct PhRttrpmTrackable {
  std::string name;
  std::optional<uint32_t> frame; // of the system's cameras
  std::optional<PhVector3d> position;
  std::optional<PhVector3d> velocity;
  std::optional<PhQuaterniond> rotation;
  std::vector<PhRttrpmPoint> points;
  std::vector<std::string> zones; // those it is in
  // How long before the packet it was measured. kUnseen: longer than can be
  // said.
  static constexpr int kUnseen = 0xFFFF;
  std::optional<int> latencyMs;
};

struct PhRttrpmPacket {
  enum class Kind {
    Motion,
    Lighting, // RTTrPL, its sister for lights: not read
    Foreign,  // written as Protobuf or Thrift: not read
  };
  Kind kind = Kind::Motion;
  uint32_t id = 0;
  // None is a sign of life: nothing is tracked now.
  std::vector<PhRttrpmTrackable> trackables;
};

// Nothing when it is not RTTrP or is cut short.
std::optional<PhRttrpmPacket> phRttrpmRead(std::string_view datagram);

// Three turns, one after the other, each about an axis as the ones before it
// left it. `order` names the axes by a digit each, 1 for x: 0x0123 is x, y, z.
std::optional<PhQuaterniond> phRttrpmRotation(int order, double first,
                                              double second, double third);

// Which way the sender's axes go. Stored by name.
enum class PhRttrpmAxes : uint8_t {
  ZUp, // x right, y into the depth of the stage, z up
  YUp, // x right, y up, z into the depth: a scene's own
};

// From where the sender counts to a scene: metres, x right, y up and z into the
// depth of the stage.
struct PhRttrpmSpace {
  PhRttrpmAxes axes = PhRttrpmAxes::ZUp;
  bool mirrorsX = false;     // its x is to the left
  bool mirrorsDepth = false; // its depth is towards the audience
  double scale = 1.0;        // metres in one of its units

  PhVector3f place(const PhVector3d &of) const; // a speed's as well
  PhQuaternionf turn(const PhQuaterniond &of) const;
  bool operator==(const PhRttrpmSpace &) const = default;

private:
  PhVector3d along(const PhVector3d &of) const;
  bool isMirrored() const;
};
