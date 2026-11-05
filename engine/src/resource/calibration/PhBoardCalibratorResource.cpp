#include "PhBoardCalibratorResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhImagePainter.hpp"
#include "PhLensCalibratorResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace {

// One colour to a board, so it can be read which is which.
const PhImagePainter::Colour kBoardColours[] = {
    {60, 220, 120}, {80, 180, 255}, {255, 200, 60}, {240, 90, 200}};

std::shared_ptr<PhImage> annotated(const PhImage &source,
                                   const std::vector<PhBoardDetection> &found) {
  auto image = std::make_shared<PhImage>(source.width(), source.height(),
                                         PhPixelFormat::RGBA8);
  std::memcpy(image->data(), source.data(), image->totalBytes());
  const PhImagePainter painter{image->data(), image->width(), image->height()};
  for (size_t b = 0; b < found.size(); ++b)
    for (const PhVector2f &pixel : found[b].pixels)
      painter.cross(pixel.x(), pixel.y(), 5,
                    kBoardColours[b % std::size(kBoardColours)]);
  return image;
}

} // namespace

struct PhBoardCalibratorResource::Impl {
  PhBoardCalibratorResource *owner = nullptr;
  mutable std::mutex mutex;
  PhResourceClaim<PhDeviceResource> camera;
  std::string sensor;
  PhResourceClaim<PhLensCalibratorResource> lensCalibrator;
  std::vector<PhBoardDetection> latest;
  PhCameraIntrinsics frameLens;
  std::string status = "Not in use.";
  std::atomic<uint64_t> seen{0};
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Annotated");
  std::jthread worker;

  void report(std::string text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = std::move(text);
    }
    owner->notifyPropertyChanged("status");
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("Board Calibrator");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    uint64_t looked = 0;
    while (!stop.stop_requested()) {
      std::shared_ptr<PhCameraSensor> picture;
      {
        std::lock_guard lock(mutex);
        if (auto *device = camera.get())
          picture = device->find<PhCameraSensor>(sensor);
      }
      auto *server =
          PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
      if (!picture || !server || !server->hasProvider()) {
        report(!picture ? "Choose a camera."
                        : "Nothing here can find a board: enable the OpenCV "
                          "plugin.");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      const uint64_t count = picture->frameCount();
      if (count == looked) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      looked = count;
      const auto frame = picture->latest();
      const auto image = frame ? phSensorPicture(*frame, {}) : nullptr;
      if (!image)
        continue;

      std::vector<PhBoardDetection> found;
      for (const PhCalibrationBoard &board : owner->boardsToFind()) {
        PhBoardDetection detection = server->detectBoard(*image, board);
        detection.width = image->width();
        detection.height = image->height();
        found.push_back(std::move(detection));
      }
      {
        std::lock_guard lock(mutex);
        latest = found;
        frameLens = frame->intrinsics;
      }
      owner->pictureSeen();
      PhCameraFrame out;
      out.stamp = frame->stamp;
      out.intrinsics = frame->intrinsics;
      out.image = annotated(*image, found);
      output->publish(std::move(out));
      ++seen;
      owner->setStreaming(true);
    }
    owner->setStreaming(false);
  }
};

PhBoardCalibratorResource::PhBoardCalibratorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
}

PhBoardCalibratorResource::~PhBoardCalibratorResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

PhSharedRef<PhDeviceResource> PhBoardCalibratorResource::getCamera() const {
  return _impl->camera.shared();
}
void PhBoardCalibratorResource::setCamera(
    PhSharedRef<PhDeviceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.set(camera.shared());
  }
  notifyPropertyChanged("camera");
}

const std::string &PhBoardCalibratorResource::getSensor() const {
  return _impl->sensor;
}
void PhBoardCalibratorResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}
std::string PhBoardCalibratorResource::getSensorListStr() const {
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhSharedRef<PhLensCalibratorResource>
PhBoardCalibratorResource::getLensCalibrator() const {
  return _impl->lensCalibrator.shared();
}
void PhBoardCalibratorResource::setLensCalibrator(
    PhSharedRef<PhLensCalibratorResource> calibrator) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lensCalibrator.set(calibrator.shared());
  }
  notifyPropertyChanged("lensCalibrator");
}

std::string PhBoardCalibratorResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

uint64_t PhBoardCalibratorResource::getPicturesSeen() const {
  return _impl->seen;
}

std::vector<PhBoardDetection> PhBoardCalibratorResource::detections() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->latest;
}

PhCameraIntrinsics PhBoardCalibratorResource::cameraLens(int width,
                                                         int height) const {
  std::lock_guard lock(_impl->mutex);
  if (auto *calibrator = _impl->lensCalibrator.get();
      calibrator && calibrator->hasSolution())
    return calibrator->getIntrinsics().resized(width, height);
  return _impl->frameLens.isValid() ? _impl->frameLens.resized(width, height)
                                    : PhCameraIntrinsics{};
}

void PhBoardCalibratorResource::say(const std::string &text) {
  _impl->report(text);
}

void PhBoardCalibratorResource::onEnable() {
  _impl->camera.setActive(true);
  _impl->lensCalibrator.setActive(true);
  _impl->report("Looking.");
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhBoardCalibratorResource::onDisable() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  _impl->camera.setActive(false);
  _impl->lensCalibrator.setActive(false);
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhBoardCalibratorResource>("BoardCalibratorResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .method("getSensorListStr", &PhBoardCalibratorResource::getSensorListStr)
      .property("camera", &PhBoardCalibratorResource::getCamera,
                &PhBoardCalibratorResource::setCamera)
      .meta(PhMeta::Description, "The camera that sees the board.")
      .property(
          "sensor",
          [](const PhBoardCalibratorResource &c) { return c.getSensor(); },
          [](PhBoardCalibratorResource &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's picture. Empty is its first.")
      .property("lensCalibrator", &PhBoardCalibratorResource::getLensCalibrator,
                &PhBoardCalibratorResource::setLensCalibrator)
      .meta(PhMeta::Description,
            "The Lens Calibrator that solved this camera's lens. With none, "
            "what the camera says of itself.")
      .readonly_property("status", &PhBoardCalibratorResource::getStatus)
      .meta(PhMeta::Transient, true);
}
