#include "PhAzureKinectConvert.hpp"

#include <algorithm>
#include <array>

namespace PhAzureKinect {

namespace {

template <typename Stream> struct Entry {
  Stream stream;
  int width;
  int height;
  int maxFps;
};

// The first of each is what a mode left to the camera gets: depth at its full
// detail in the view people are usually in, and colour that costs little to
// decode.
constexpr Entry<k4a_depth_mode_t> kDepthModes[] = {
    {K4A_DEPTH_MODE_NFOV_UNBINNED, 640, 576, 30},
    {K4A_DEPTH_MODE_NFOV_2X2BINNED, 320, 288, 30},
    {K4A_DEPTH_MODE_WFOV_2X2BINNED, 512, 512, 30},
    {K4A_DEPTH_MODE_WFOV_UNBINNED, 1024, 1024, 15},
};
constexpr Entry<k4a_color_resolution_t> kColorModes[] = {
    {K4A_COLOR_RESOLUTION_720P, 1280, 720, 30},
    {K4A_COLOR_RESOLUTION_1080P, 1920, 1080, 30},
    {K4A_COLOR_RESOLUTION_1440P, 2560, 1440, 30},
    {K4A_COLOR_RESOLUTION_1536P, 2048, 1536, 30},
    {K4A_COLOR_RESOLUTION_2160P, 3840, 2160, 30},
    {K4A_COLOR_RESOLUTION_3072P, 4096, 3072, 15},
};
constexpr std::array kRates = {5, 15, 30};
// What keeps the IMU running when neither stream is wanted.
constexpr k4a_depth_mode_t kLightestDepth = K4A_DEPTH_MODE_NFOV_2X2BINNED;

template <typename Stream, size_t N>
std::vector<PhDepthCameraMode> modesOf(const Entry<Stream> (&table)[N]) {
  std::vector<PhDepthCameraMode> modes;
  for (const Entry<Stream> &entry : table)
    for (int fps : kRates)
      if (fps <= entry.maxFps)
        modes.push_back({entry.width, entry.height, fps});
  std::sort(modes.begin(), modes.end());
  return modes;
}

template <typename Stream, size_t N>
const Entry<Stream> *find(const Entry<Stream> (&table)[N],
                          const PhDepthCameraMode &mode) {
  for (const Entry<Stream> &entry : table)
    if (entry.width == mode.width && entry.height == mode.height &&
        mode.fps <= entry.maxFps &&
        std::ranges::find(kRates, mode.fps) != kRates.end())
      return &entry;
  return nullptr;
}

k4a_fps_t toFps(int fps) {
  switch (fps) {
  case 5:
    return K4A_FRAMES_PER_SECOND_5;
  case 15:
    return K4A_FRAMES_PER_SECOND_15;
  default:
    return K4A_FRAMES_PER_SECOND_30;
  }
}

} // namespace

std::vector<PhDepthCameraMode> depthModes() { return modesOf(kDepthModes); }

std::vector<PhDepthCameraMode> colorModes() { return modesOf(kColorModes); }

StreamChoice chooseStreams(bool wantDepth, const PhDepthCameraMode &depthMode,
                           bool wantColor, const PhDepthCameraMode &colorMode) {
  StreamChoice choice;
  int fps = kRates.back();
  // Which stream is it, and does it hold the rate down by being asked to.
  const auto pick = [&](const auto &table, const PhDepthCameraMode &mode,
                        bool &asked) {
    const auto *entry = find(table, mode);
    asked = entry != nullptr;
    if (asked)
      fps = std::min(fps, mode.fps);
    else
      choice.fellBack |= !mode.isDefault();
    return entry ? entry : &table[0];
  };

  bool depthAsked = false;
  bool colorAsked = false;
  if (wantDepth) {
    const auto *entry = pick(kDepthModes, depthMode, depthAsked);
    choice.depth = entry->stream;
    fps = std::min(fps, entry->maxFps);
  }
  if (wantColor) {
    const auto *entry = pick(kColorModes, colorMode, colorAsked);
    choice.color = entry->stream;
    fps = std::min(fps, entry->maxFps);
  }
  if (!wantDepth && !wantColor)
    choice.depth = kLightestDepth;

  choice.fellBack |= (depthAsked && depthMode.fps != fps) ||
                     (colorAsked && colorMode.fps != fps);
  choice.fps = toFps(fps);
  return choice;
}

DepthRange depthRange(k4a_depth_mode_t mode) {
  switch (mode) {
  case K4A_DEPTH_MODE_NFOV_2X2BINNED:
    return {0.5f, 5.8f};
  case K4A_DEPTH_MODE_NFOV_UNBINNED:
    return {0.5f, 4.0f};
  case K4A_DEPTH_MODE_WFOV_2X2BINNED:
    return {0.25f, 3.0f};
  case K4A_DEPTH_MODE_WFOV_UNBINNED:
    return {0.25f, 2.5f};
  default:
    return {};
  }
}

PhCameraIntrinsics intrinsicsOf(const k4a_calibration_camera_t &camera) {
  const auto &in = camera.intrinsics.parameters.param;
  PhCameraIntrinsics k;
  k.width = camera.resolution_width;
  k.height = camera.resolution_height;
  k.fx = in.fx;
  k.fy = in.fy;
  k.cx = in.cx;
  k.cy = in.cy;
  // Every retail camera's model. The SDK's formula is OpenCV's, term for term.
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {in.k1, in.k2, in.p1, in.p2, in.k3, in.k4, in.k5, in.k6};
  return k;
}

PhMatrix4f toMatrix(const k4a_calibration_extrinsics_t &extrinsics) {
  PhMatrix4f m = PhMatrix4f::Identity();
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col)
      m(row, col) = extrinsics.rotation[row * 3 + col];
    m(row, 3) = extrinsics.translation[row] * 0.001f;
  }
  return m;
}

} // namespace PhAzureKinect
