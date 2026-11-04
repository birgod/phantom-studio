#pragma once

#include <PhQuaternion.hpp>
#include <PhVector.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The FreeD protocol's position message, type D1, as the Vinten Radamec free-d
// operators guide defines it: 29 bytes, most significant first.
//
//   D1  camera  pan tilt roll  x y height  zoom focus  spare  checksum
//        1 byte  3 bytes each   3 each      3 each      2       1
//
// Angles are in 1/32768 degree and positions in 1/64 mm, both signed; zoom and
// focus are unsigned in units of the encoder's own, which only a table of the
// lens makes sense of; spare is the sender's to define (some carry the iris).
// The checksum is 0x40 less every other byte, modulo 256.
//
// The studio's axes are right handed with Z up: X and Y on the floor, and a
// camera at no pan looks down +Y. Pan is clockwise seen from above, tilt
// upwards, roll clockwise seen from behind.
struct PhFreeDPacket {
  uint8_t camera = 0;
  double pan = 0.0;  // degrees
  double tilt = 0.0; // degrees
  double roll = 0.0; // degrees
  double x = 0.0;    // millimetres
  double y = 0.0;    // millimetres
  double height = 0.0;
  uint32_t zoom = 0;  // 24 bits
  uint32_t focus = 0; // 24 bits
  uint16_t spare = 0;
};

inline constexpr size_t kPhFreeDPacketSize = 29;

std::string phFreeDEncode(const PhFreeDPacket &packet);

// Every D1 in `data`, which may hold several, or the middle of a stream. A
// message that starts like one and fails its checksum counts in `rejected`.
std::vector<PhFreeDPacket> phFreeDDecode(const std::string &data,
                                         int *rejected = nullptr);

// Into a scene's axes -- x right, y up, z forward, left handed, metres, looking
// down +z at no rotation. X stays, Y and Z swap: a mirror, as for any right
// handed Z-up source.
PhVector3f phFreeDPosition(const PhFreeDPacket &packet);
PhQuaternionf phFreeDRotation(const PhFreeDPacket &packet);
