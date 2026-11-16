#pragma once

#include "calibration/PhCameraRig.hpp"
#include "core/PhImage.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

// One camera of a rig: its lens, and how it is turned (rig from camera, the
// rig's frame being optical, x right, y down, z forward).
struct PhPanoramaCamera {
  PhCameraIntrinsics lens;
  PhQuaternionf rotation;
};

struct PhPanoramaOptions {
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  int height = 1024;
  // Turns the rig within the picture, which is the scene's frame as an
  // environment reads it (`environment.hlsli`). Without it the middle of an
  // equirectangular picture is where the rig's frame looks, the right of it to
  // its right, the top of it above.
  PhQuaternionf orientation;
  // Degrees off a camera's axis to use, for a fisheye's circle within its
  // frame. 0 is all of the frame.
  float maxAngle = 0.0f;
  // How quickly one camera gives way to another: a place's weight in a camera
  // is how far it is from the edge of what that camera sees, to this power. 1
  // fades across all of an overlap, which doubles whatever parallax leaves
  // misaligned; large values cut half way across it.
  float seamSharpness = 4.0f;

  bool operator==(const PhPanoramaOptions &other) const;
};

// The picture a layout takes at a height: `width` follows from its shape.
PH_API int phPanoramaWidth(PhEnvironmentLayout layout, int height);

// All the cameras of a rig as one picture of all around it, one per stream. It
// keeps a table of what each place reads from, so a picture costs only the
// sampling once that has been built. Not thread safe: one stream, one thread.
class PH_API PhPanoramaStitcher {
public:
  // `pictures` has one for each camera, null for one that sent none, whose part
  // of the picture is left to the others (or transparent, where nobody else
  // sees it). RGBA8 out. RGB8 and RGBA8 are read directly; anything else is
  // converted first, which costs a picture's worth for each.
  std::shared_ptr<PhImage> stitch(const std::vector<const PhImage *> &pictures,
                                  const std::vector<PhPanoramaCamera> &cameras,
                                  const PhPanoramaOptions &options);
  // The same into a picture of the right size and format, for one being reused.
  bool stitchInto(const std::vector<const PhImage *> &pictures,
                  const std::vector<PhPanoramaCamera> &cameras,
                  const PhPanoramaOptions &options, PhImage &into);

  // What to multiply each camera's channels by. Fewer than the cameras leaves
  // the rest at 1.
  void setGains(const std::vector<PhVector3f> &gains);
  // What the last pictures had for the places two cameras share, for
  // phSolveRigGains. It looks at one place in `spacing` each way.
  std::vector<PhRigOverlapColour>
  measureOverlaps(const std::vector<const PhImage *> &pictures,
                  int spacing = 8) const;

private:
  struct Sample {
    uint32_t pixel = 0;  // the top left of the four it falls between
    uint16_t alongX = 0; // 0..256 towards the next column
    uint16_t alongY = 0; // 0..256 towards the next row
    uint16_t weight = 0; // of the camera's share, all of a place's being 2^15
    uint16_t camera = 0;
  };
  struct Row {
    std::vector<uint8_t> counts; // samples for each place along it
    std::vector<Sample> samples;
  };

  void build(const std::vector<PhPanoramaCamera> &cameras,
             const PhPanoramaOptions &options, int width, int height);

  std::vector<Row> _rows;
  std::vector<PhPanoramaCamera> _cameras;
  PhPanoramaOptions _options;
  int _width = 0;
  int _height = 0;
  std::vector<std::array<std::array<uint8_t, 256>, 3>> _gainTables;
  std::vector<PhVector3f> _gains;
};
