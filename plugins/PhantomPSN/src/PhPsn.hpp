#pragma once

#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// PosiStageNet 2, the protocol by which tracking systems tell a show's other
// machines where people and things are (posistage.net). Datagrams of chunks,
// each a 32-bit little-endian header (id, length, whether it holds chunks) and
// its data; a chunk nobody knows is stepped over.
//
// Positions are metres with x right, y up and z into the depth of the stage,
// which are a scene's own axes. An orientation is an axis whose length is the
// angle about it.

inline constexpr int kPhPsnPort = 56565;
inline constexpr const char *kPhPsnGroup = "236.10.10.10";
inline constexpr int kPhPsnMostTrackerId = 0xFFFF;

// What one datagram says of a tracker. A server sends what it has.
struct PhPsnTracker {
  int id = 0;
  std::optional<PhVector3f> position;     // m
  std::optional<PhVector3f> velocity;     // m/s
  std::optional<PhVector3f> orientation;  // axis * radians
  std::optional<PhVector3f> acceleration; // m/s^2
  std::optional<PhVector3f> target;       // m: where it is on its way to
  // 0: it is not seen now.
  std::optional<float> validity;
  // When it was measured, on the server's clock.
  std::optional<uint64_t> timestampUs;
};

struct PhPsnHeader {
  // Since the server started, as this packet was sent.
  uint64_t timestampUs = 0;
  int versionHigh = 2;
  int versionLow = 3;
  // Which frame this is part of, 0 to 255 and round again, and how many
  // packets that frame is.
  int frameId = 0;
  int packets = 1;
};

struct PhPsnPacket {
  enum class Kind {
    Data,
    Info,
    Old, // of version 1, which is written another way and is not read
  };
  Kind kind = Kind::Data;
  PhPsnHeader header;
  std::vector<PhPsnTracker> trackers;             // Data
  std::string system;                             // Info
  std::vector<std::pair<int, std::string>> names; // Info
};

// Nothing for what is not PosiStageNet, or is cut short.
std::optional<PhPsnPacket> phPsnRead(std::string_view datagram);

// The frame as the packets it takes: a datagram has room for some fourteen
// trackers. `header.packets` is worked out here.
std::vector<std::string>
phPsnWriteData(PhPsnHeader header, const std::vector<PhPsnTracker> &trackers);
std::vector<std::string>
phPsnWriteInfo(PhPsnHeader header, std::string_view system,
               const std::map<int, std::string> &names);

PhQuaternionf phPsnRotation(const PhVector3f &orientation);
PhVector3f phPsnOrientation(const PhQuaternionf &rotation);

// How a tracker is asked for: by its number, or by its name.
struct PhPsnTrackerKey {
  std::string name;
  int id = -1; // when it is a number

  PhPsnTrackerKey() = default;
  explicit PhPsnTrackerKey(std::string_view text);
  bool isEmpty() const { return id < 0 && name.empty(); }
  bool isFor(int trackerId, std::string_view trackerName) const {
    return id >= 0 ? id == trackerId : !name.empty() && name == trackerName;
  }
};
