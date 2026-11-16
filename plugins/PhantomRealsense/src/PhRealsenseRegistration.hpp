#pragma once

#include <optional>
#include <vector>

#include <librealsense2/rs.hpp>

class PhImage;

// Colour registered onto the depth grid, in the same pass that turns depth
// into metres: what rs2::align(RS2_STREAM_DEPTH) does, without its general
// machinery. Each depth pixel's ray, scaled by its depth, is moved into the
// colour camera and projected there; the rays never change while a stream
// runs, so they are worked out once.
//
// Only for lenses with no distortion -- every D400 depth and colour stream.
// make() says no to anything else, which keeps rs2::align.
class PhRealsenseColorRegistration {
public:
  static std::optional<PhRealsenseColorRegistration>
  make(const rs2::video_stream_profile &depth,
       const rs2::video_stream_profile &color);

  // Depth in metres into `metres` (R32F), and the colour each reading sees
  // into `registered` (RGB8, black where none does), both on the depth grid
  // and both already sized to it. False when the frames are not the ones this
  // was made for.
  bool process(const rs2::depth_frame &depth, const rs2::video_frame &color,
               float depthScale, PhImage &metres, PhImage &registered) const;

private:
  rs2_intrinsics _color{};
  rs2_extrinsics _toColor{};
  int _width = 0;
  int _height = 0;
  std::vector<float> _rayX;
  std::vector<float> _rayY;
};
