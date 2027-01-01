#include "PhCyclesRenderer.hpp"

#include <core/PhLog.hpp>
#include <render/PhSceneShot.hpp>
#include "PhCyclesScene.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include <device/device.h>
#include <scene/scene.h>
#include <session/buffers.h>
#include <session/output_driver.h>
#include <session/session.h>
#include <util/path.h>

namespace {
// Takes the picture when it is done.
class Taken : public ccl::OutputDriver {
public:
  explicit Taken(PhShotPicture &picture) : _picture(picture) {}

  void write_render_tile(const Tile &tile) override {
    const int width = tile.size.x, height = tile.size.y;
    if (tile.size.x != tile.full_size.x || tile.size.y != tile.full_size.y)
      return;
    const size_t row = size_t(width) * 4;
    std::vector<float> pixels(row * size_t(height));
    if (!tile.get_pass_pixels("combined", 4, pixels.data()))
      return;
    // Its rows are from the bottom.
    for (int y = 0; y < height / 2; ++y)
      std::swap_ranges(pixels.begin() + std::ptrdiff_t(row * size_t(y)),
                       pixels.begin() + std::ptrdiff_t(row * size_t(y + 1)),
                       pixels.begin() +
                           std::ptrdiff_t(row * size_t(height - 1 - y)));
    _picture.width = width;
    _picture.height = height;
    _picture.pixels = std::move(pixels);
  }

private:
  PhShotPicture &_picture;
};
} // namespace

struct PhCyclesRenderer::Impl {
  ccl::SessionParams session;
  ccl::SceneParams scene;
  bool hasDrawn = false;
};

PhCyclesRenderer::PhCyclesRenderer(const std::filesystem::path &kernels)
    : _impl(std::make_unique<Impl>()) {
  ccl::path_init(kernels.string(), kernels.string());
}

PhCyclesRenderer::~PhCyclesRenderer() = default;

bool PhCyclesRenderer::open(bool onProcessor, std::string &error) {
  ccl::vector<ccl::DeviceInfo> devices;
  if (!onProcessor)
    devices = ccl::Device::available_devices(ccl::DEVICE_MASK_METAL);
  if (devices.empty())
    devices = ccl::Device::available_devices(ccl::DEVICE_MASK_CPU);
  if (devices.empty()) {
    error = "there is nothing here it runs on";
    return false;
  }
  ccl::SessionParams &session = _impl->session;
  session.device = devices.front();
  session.denoise_device = devices.front();
  session.background = true;
  session.headless = true;
  // Else a large picture goes by way of the disk.
  session.use_auto_tile = false;
  PH_LOG_INFO("Cycles: draws on {}", session.device.description);
  return true;
}

bool PhCyclesRenderer::render(const PhSceneShot &shot,
                              const PhShotQuality &quality,
                              PhShotPicture &picture,
                              std::map<std::string, int> &leftOut,
                              std::string &error, const std::stop_token &stop) {
  picture = {};
  if (shot.width < 1 || shot.height < 1) {
    error = "the picture has no size";
    return false;
  }
  if (!_impl->hasDrawn && _impl->session.device.type != ccl::DEVICE_CPU)
    PH_LOG_INFO("Cycles: makes its kernels ready for this scene, which takes a "
                "minute or two the first time");
  ccl::SessionParams &params = _impl->session;
  params.samples = std::clamp(quality.rays, 1, PhShotQuality::MostRays);

  ccl::Session session(params, _impl->scene);
  session.set_output_driver(ccl::make_unique<Taken>(picture));
  phFillCyclesScene(shot, quality, params.device.type != ccl::DEVICE_CPU,
                    *session.scene, leftOut);

  ccl::BufferParams buffers;
  buffers.width = buffers.full_width = shot.width;
  buffers.height = buffers.full_height = shot.height;
  session.reset(params, buffers);
  {
    const std::stop_callback ends(
        stop, [&] { session.progress.set_cancel("stopped"); });
    session.start();
    session.wait();
  }
  if (stop.stop_requested()) {
    error = "stopped";
    return false;
  }
  if (session.progress.get_error()) {
    error = session.progress.get_error_message();
    return false;
  }
  if (picture.pixels.empty()) {
    error = "no picture came of it";
    return false;
  }
  _impl->hasDrawn = true;
  return true;
}
