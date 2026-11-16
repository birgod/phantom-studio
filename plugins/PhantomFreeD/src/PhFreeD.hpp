#pragma once

#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <serial/PhSerial.hpp>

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
inline constexpr int kPhFreeDDefaultPort = 40000;

// The serial line the operators guide defines: RS-422 at 38.4 kbaud, 8 data
// bits, odd parity, one stop bit.
inline PhSerialConfig phFreeDSerialLine() {
  PhSerialConfig config;
  config.baud = 38400;
  config.dataBits = 8;
  config.parity = PhSerialParity::Odd;
  config.stopBits = PhSerialStopBits::One;
  return config;
}

std::string phFreeDEncode(const PhFreeDPacket &packet);

// Every D1 in `data`, which may hold several, or the middle of a stream. A
// message that starts like one and fails its checksum counts in `rejected`.
std::vector<PhFreeDPacket> phFreeDDecode(const std::string &data,
                                         int *rejected = nullptr);

// D1 messages as a serial line carries them: chunks that end anywhere, and a
// first chunk that starts in the middle of one. What a chunk leaves of a
// message waits for the next. A message that fails its checksum counts only
// once the stream has been in step: before that, a byte that happens to be
// 0xD1 inside a message is not a damaged message.
class PhFreeDStream {
public:
  std::vector<PhFreeDPacket> feed(const std::string &chunk);
  int rejected() const { return _rejected; }
  void reset();

private:
  std::string _pending;
  bool _inStep = false;
  int _rejected = 0;
};

// Into a scene's axes -- x right, y up, z forward, left handed, metres, looking
// down +z at no rotation. X stays, Y and Z swap: a mirror, as for any right
// handed Z-up source.
PhVector3f phFreeDPosition(const PhFreeDPacket &packet);
PhQuaternionf phFreeDRotation(const PhFreeDPacket &packet);

// The other way: a pose in a scene's axes into the message's pan, tilt, roll
// and position. Of the pans a whole turn apart, the one nearest `nearPan`:
// the field reaches +-256 degrees, so a head panning on past the back keeps
// going rather than jumping a turn, as long as it can.
void phFreeDSetPose(PhFreeDPacket &packet, const PhVector3f &position,
                    const PhQuaternionf &rotation, double nearPan = 0.0);
