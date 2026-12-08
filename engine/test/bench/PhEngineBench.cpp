// How long the engine's per-frame CPU work takes: the picture and sound paths
// a live show runs every frame (conversions, resampling, the inputs a model
// is given, depth). Not a test: run it by hand before and after a change,
// pinned to one core (`taskset -c 2 PhEngineBench`; a machine with
// performance and efficiency cores otherwise gives either). An argument keeps
// only the cases whose name contains it. A case that runs through the SIMD
// kernels (simd/) is timed on each instruction set; PH_SIMD_TARGET does not
// apply.
#include "audio/PhResample.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhYuvConversion.hpp"
#include "cv/PhMatting.hpp"
#include "cv/PhObjectDetection.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "cv/PhPoseEstimation.hpp"
#include "cv/PhUndistort.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "simd/PhSimd.hpp"
#include "simd/PhSimdBlend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <functional>
#include <string>
#include <vector>

namespace {

std::string filter;

// The fastest and the middle of `runs`, after one run to warm up.
void bench(const char *name, int runs, const std::function<void()> &work) {
  if (!filter.empty() && std::string(name).find(filter) == std::string::npos)
    return;
  work();
  std::vector<double> times;
  for (int i = 0; i < runs; ++i) {
    const auto start = std::chrono::steady_clock::now();
    work();
    times.push_back(std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start)
                        .count());
  }
  std::sort(times.begin(), times.end());
  std::printf("%-40s %9.3f ms  (median %9.3f)\n", name, times.front(),
              times[times.size() / 2]);
}

// The same on each instruction set the SIMD kernels have here (and the plain
// loop, "scalar"): what a case that runs through simd/ gains on each.
void benchEachTarget(const char *name, int runs,
                     const std::function<void()> &work) {
  for (const std::string &target : phSimdTargets()) {
    phSimdUseTarget(target);
    bench(std::format("{} [{}]", name, target).c_str(), runs, work);
  }
  phSimdUseTarget("");
}

// Bytes that look like nothing in particular, the same on every run.
void fill(PhImage &image) {
  uint32_t state = 12345;
  for (size_t i = 0; i < image.totalBytes(); ++i) {
    state = state * 1664525u + 1013904223u;
    image.data()[i] = static_cast<uint8_t>(state >> 24);
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 1)
    filter = argv[1];

  PhImage rgba(1920, 1080, PhPixelFormat::RGBA8);
  PhImage over(1920, 1080, PhPixelFormat::RGBA8);
  PhImage rgb(1920, 1080, PhPixelFormat::RGB8);
  PhImage grey(1920, 1080, PhPixelFormat::R8);
  PhImage nv12(1920, 1080, PhPixelFormat::NV12);
  for (PhImage *image : {&rgba, &over, &rgb, &grey, &nv12})
    fill(*image);

  using PhImageOps::BlendMode;
  bench("resize RGBA 1080p -> 720p", 15,
        [&] { PhImageOps::resize(rgba, 1280, 720); });
  bench("resize RGB 1080p -> 640x360", 15,
        [&] { PhImageOps::resize(rgb, 640, 360); });
  bench("resize RGBA 720p -> 1080p", 15, [&] {
    static auto small = PhImageOps::resize(rgba, 1280, 720);
    PhImageOps::resize(*small, 1920, 1080);
  });
  bench("resize nearest RGBA 1080p -> 720p", 15, [&] {
    PhImageOps::resize(rgba, 1280, 720, PhImageOps::ResizeFilter::Nearest);
  });
  bench("crop RGBA 1080p -> 960x540", 15,
        [&] { PhImageOps::crop(rgba, 480, 270, 960, 540); });
  bench("convert RGBA -> RGB 1080p", 15,
        [&] { PhImageOps::convert(rgba, PhPixelFormat::RGB8); });
  bench("convert RGB -> RGBA 1080p", 15,
        [&] { PhImageOps::convert(rgb, PhPixelFormat::RGBA8); });
  bench("convert RGBA -> BGRA 1080p", 15,
        [&] { PhImageOps::convert(rgba, PhPixelFormat::BGRA8); });
  bench("convert RGBA -> grey 1080p", 15,
        [&] { PhImageOps::convert(rgba, PhPixelFormat::R8); });
  bench("convert NV12 -> RGBA 1080p", 15,
        [&] { PhImageOps::convert(nv12, PhPixelFormat::RGBA8); });
  {
    // What a card's UHD signal costs every frame, in and out.
    constexpr int kWidth = 3840, kHeight = 2160;
    PhImage uyvy(kWidth / 2, kHeight, PhPixelFormat::BGRA8); // 4 bytes a pair
    PhImage bgra(kWidth, kHeight, PhPixelFormat::BGRA8);
    fill(uyvy);
    fill(bgra);
    std::vector<uint8_t> out(static_cast<size_t>(kWidth) * kHeight * 4);
    const PhYuvEncoding bt709{PhYuvMatrix::BT709, false};
    benchEachTarget("convert UYVY -> BGRA 2160p", 7, [&] {
      phConvertUyvyToBgra(uyvy.data(), kWidth * 2, out.data(), kWidth * 4,
                          kWidth, kHeight, bt709);
    });
    benchEachTarget("convert BGRA -> UYVY 2160p", 7, [&] {
      phConvertBgraToUyvy(bgra.data(), kWidth * 4, out.data(), kWidth * 2,
                          kWidth, kHeight, bt709);
    });
    benchEachTarget("convert BGRA -> v210 2160p", 7, [&] {
      phConvertBgraToV210(bgra.data(), kWidth * 4, out.data(), kWidth / 6 * 16,
                          kWidth, kHeight, bt709);
    });
  }
  benchEachTarget("blend normal 1080p", 7, [&] {
    PhImageOps::blend(rgba, over, BlendMode::Normal, 0.5f);
  });
  benchEachTarget("blend multiply 1080p", 7, [&] {
    PhImageOps::blend(rgba, over, BlendMode::Multiply, 1.0f);
  });
  std::vector<uint8_t> row(rgba.data(), rgba.data() + rgba.totalBytes());
  benchEachTarget("blend kernel alone 1080p", 15, [&] {
    phSimdBlendRgba8(row.data(), over.data(), 1920 * 1080,
                     PhSimdBlendMode::Normal, 0.5f);
  });

  PhCameraIntrinsics lens;
  lens.width = 1920;
  lens.height = 1080;
  lens.fx = lens.fy = 1100.0f;
  lens.cx = 960.0f;
  lens.cy = 540.0f;
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs = {-0.2f, 0.05f, 0.001f, -0.001f, 0.0f, 0.0f, 0.0f, 0.0f};
  PhUndistorter undistorter;
  bench("undistort RGBA 1080p", 15,
        [&] { undistorter.apply(rgba, lens, PhUndistortFit::SameLens); });

  float scale = 0.0f;
  bench("detector input 1080p -> 416", 15,
        [&] { phDetectorInput(rgb, 416, scale); });
  PhPoseCrop crop{960.0f, 540.0f, 400.0f, 800.0f};
  bench("pose input 1080p -> 192x256", 15,
        [&] { phPoseInput(rgb, crop, 192, 256); });
  bench("matting input 1080p -> 512x288", 15, [&] {
    phMattingInput(rgb, 512, 288, false, PhMattingValues::ImageNet);
  });

  PhImage depth(848, 480, PhPixelFormat::R32F);
  auto *metres = reinterpret_cast<float *>(depth.data());
  for (int i = 0; i < 848 * 480; ++i)
    metres[i] = 0.5f + static_cast<float>((i * 7919L) % 4000) / 1000.0f;
  PhCameraIntrinsics depthLens;
  depthLens.width = 848;
  depthLens.height = 480;
  depthLens.fx = depthLens.fy = 420.0f;
  depthLens.cx = 424.0f;
  depthLens.cy = 240.0f;
  PhImage depthColour(848, 480, PhPixelFormat::RGB8);
  fill(depthColour);
  bench("depth -> point cloud 848x480", 15,
        [&] { PhDepthOps::depthToPointCloud(depth, depthLens, &depthColour); });
  bench("colorize depth 848x480", 15,
        [&] { PhDepthOps::colorizeDepth(depth, 0.3f, 5.0f); });

  PhImage flow(640, 360, PhPixelFormat::RG32F);
  auto *motion = reinterpret_cast<float *>(flow.data());
  for (int i = 0; i < 640 * 360 * 2; ++i)
    motion[i] = std::sin(i * 0.001f) * 4.0f;
  bench("colorize flow 640x360", 15, [&] { phColorizeFlow(flow, 4.0f); });

  std::vector<float> sound(48000 * 10);
  for (size_t i = 0; i < sound.size(); ++i)
    sound[i] = std::sin(static_cast<float>(i) * 0.05f) * 0.5f;
  bench("resample 48k -> 16k, 10 s", 7, [&] {
    PhStreamResampler resampler(48000, 16000);
    std::vector<float> out;
    for (size_t i = 0; i < sound.size(); i += 480)
      resampler.push(sound.data() + i, 480, out);
  });
  bench("resample 24k -> 48k, 10 s", 7, [&] {
    PhStreamResampler resampler(24000, 48000);
    std::vector<float> out;
    for (size_t i = 0; i < sound.size() / 2; i += 240)
      resampler.push(sound.data() + i, 240, out);
  });
  bench("resample 44.1k -> 48k, 10 s", 7, [&] {
    PhStreamResampler resampler(44100, 48000);
    std::vector<float> out;
    for (size_t i = 0; i < sound.size() * 441 / 480; i += 441)
      resampler.push(sound.data() + i, 441, out);
  });
  return 0;
}
