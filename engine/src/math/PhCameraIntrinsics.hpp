#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>

// How a lens bends rays: the models OpenCV and ROS's camera_info share, so
// coefficients pass through unchanged. They act on normalized image coordinates
// (x / z, y / z).
//
//   BrownConrady         k1 k2 p1 p2 k3 k4 k5 k6: ideal -> distorted. Zero
//                        k4..k6 is OpenCV's five coefficient model.
//   InverseBrownConrady  the same polynomial, distorted -> ideal
//   KannalaBrandt4       fisheye, k1 k2 k3 k4: OpenCV's cv::fisheye
enum class PhLensDistortion : uint8_t {
  None,
  BrownConrady,
  InverseBrownConrady,
  KannalaBrandt4,
};

// A box in ideal coordinates: at unit depth, x right, y down.
struct PhIdealFrame {
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;
  float width() const { return right - left; }
  float height() const { return bottom - top; }
};

// A camera's or a projector's optics, in pixels of the image it was measured
// on: what a calibration yields and what every part of the engine that relates
// pixels to rays reads.
//
// Points are in the optical frame: x right, y down, z forward, right handed.
// Pixel centres are at whole coordinates -- pixel (0, 0) covers -0.5..0.5 -- as
// OpenCV and librealsense have them. A half-pixel slip here is millimetres at
// arm's length, between two things that both look right on their own.
struct PH_API PhCameraIntrinsics {
  int width = 0;
  int height = 0;
  float fx = 0.0f;
  float fy = 0.0f;
  float cx = 0.0f;
  float cy = 0.0f;
  PhLensDistortion distortion = PhLensDistortion::None;
  std::array<float, 8> coeffs{};

  bool isValid() const { return width > 0 && height > 0 && fx > 0 && fy > 0; }
  // Whether the lens bends anything: a model with every coefficient zero (what
  // many depth cameras report) does not.
  bool hasDistortion() const;

  // Normalized image coordinates, ideal <-> what the lens makes of them. A
  // fisheye's undistort cannot reach 90 degrees off axis and stops just short.
  PhVector2f distort(const PhVector2f &ideal) const;
  PhVector2f undistort(const PhVector2f &distorted) const;

  // Optical-frame point -> pixel, through the lens. Undefined for z <= 0.
  PhVector2f project(const PhVector3f &point) const;
  // Pixel seen at depth `z` -> optical-frame point, through the lens.
  PhVector3f deproject(float u, float v, float z) const;

  // A direction -> pixel, of any length, and for a fisheye behind the lens's
  // plane too, where a point cannot be divided by its z. False where the lens
  // has no answer: behind any other lens, and past where a fisheye's polynomial
  // turns back. The pixel may be outside the picture.
  bool projectDirection(const PhVector3f &direction, PhVector2f &pixel) const;
  // Pixel -> a direction of length one, past 90 degrees off axis for a fisheye.
  PhVector3f rayThrough(float u, float v) const;

  // The same frame on a grid of another size.
  PhCameraIntrinsics resized(int newWidth, int newHeight) const;
  // The middle of the frame filling a picture of another shape: scaled until it
  // covers it, and what overhangs cut off, as a camera crops to its target.
  PhCameraIntrinsics filling(int newWidth, int newHeight) const;

  // The picture's own edges, straight: half a pixel outside its outer centres.
  PhIdealFrame straightFrame() const;
  // Where the picture looks through the lens: the straight frame grown to take
  // in every pixel's ray, sampled on a grid of `columns` by `rows`, but to no
  // more than `mostOverscan` times its own size (a fisheye looks further than
  // any straight frame can).
  PhIdealFrame coverFrame(float mostOverscan = 2.0f, int columns = 65,
                          int rows = 37) const;

  // An ideal pinhole with a vertical field of view, centred: how a rendered or
  // simulated camera (MuJoCo's fovy) describes itself.
  static PhCameraIntrinsics fromFovY(int width, int height, float fovYRadians);

  bool operator==(const PhCameraIntrinsics &) const = default;
};

// From clip space where `frame` is -1 to 1 (y up) to one where `wider` is:
// multiplied onto a view-projection drawn for `frame`, it draws `wider`.
PH_API PhMatrix4f phOverscanMatrix(const PhIdealFrame &frame,
                                   const PhIdealFrame &wider);
