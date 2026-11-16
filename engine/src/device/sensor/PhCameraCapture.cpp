#include "device/sensor/PhCameraCapture.hpp"

#include "core/PhImageOps.hpp"
#include "device/sensor/PhSensors.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr float kSteadyShare = 0.9f; // of the change, to count as arrived
constexpr float kFewestLevels = 3.0f;
constexpr double kLongestChange = 2.5; // seconds to look for it arriving

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

std::shared_ptr<const PhImage> inFormat(const PhCameraFrame &frame,
                                        PhPixelFormat format) {
  if (!frame.image)
    return nullptr;
  return frame.image->format() == format
             ? frame.image
             : std::shared_ptr<const PhImage>(
                   PhImageOps::convert(*frame.image, format));
}

float meanOf(const PhImage &gray) {
  const size_t count = static_cast<size_t>(gray.width()) * gray.height();
  double sum = 0.0;
  for (size_t i = 0; i < count; i += 11)
    sum += gray.data()[i];
  return static_cast<float>(sum / static_cast<double>(count / 11 + 1));
}

} // namespace

std::shared_ptr<const PhCameraFrame>
phNextCameraFrame(const std::stop_token &stop, PhCameraSensor &picture,
                  uint64_t &seen, double longest) {
  const auto start = Clock::now();
  while (!stop.stop_requested() && secondsSince(start) < longest) {
    const uint64_t count = picture.frameCount();
    if (count != seen) {
      seen = count;
      return picture.latest();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return nullptr;
}

float phMeasureCameraSettle(const std::stop_token &stop,
                            PhCameraSensor &picture,
                            const std::function<void(bool)> &show) {
  show(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(800));
  uint64_t seen = picture.frameCount();
  const auto first = phNextCameraFrame(stop, picture, seen);
  const auto dark = first ? inFormat(*first, PhPixelFormat::R8) : nullptr;
  if (!dark)
    return -1.0f;
  const float black = meanOf(*dark);

  show(true);
  const auto start = Clock::now();
  std::vector<std::pair<double, float>> means;
  while (!stop.stop_requested() && secondsSince(start) < kLongestChange) {
    const auto frame = phNextCameraFrame(stop, picture, seen);
    const auto gray = frame ? inFormat(*frame, PhPixelFormat::R8) : nullptr;
    if (!gray)
      return -1.0f;
    const float mean = meanOf(*gray);
    means.emplace_back(secondsSince(start), mean);
    // Steady for three pictures, and up from where it was.
    if (means.size() >= 4 && mean - black >= kFewestLevels) {
      const float span = mean - black;
      bool steady = true;
      for (size_t i = means.size() - 3; i < means.size(); ++i)
        steady = steady && std::abs(means[i].second - mean) <= 0.01f * span;
      if (steady)
        break;
    }
  }
  if (means.empty() || means.back().second - black < kFewestLevels)
    return -1.0f;
  const float arrived = black + kSteadyShare * (means.back().second - black);
  for (const auto &[seconds, mean] : means)
    if (mean >= arrived)
      return static_cast<float>(seconds) * 1.25f + 0.03f;
  return static_cast<float>(means.back().first) * 1.25f + 0.03f;
}

std::shared_ptr<const PhImage>
phAverageCameraFrames(const std::stop_token &stop, PhCameraSensor &picture,
                      int frames, PhPixelFormat format) {
  uint64_t seen = picture.frameCount();
  // The picture on its way now may have been started before the change, if
  // anything held things up. The one after it cannot have been.
  if (!phNextCameraFrame(stop, picture, seen))
    return nullptr;
  std::vector<std::shared_ptr<const PhImage>> taken;
  for (int i = 0; i < std::max(frames, 1); ++i) {
    const auto frame = phNextCameraFrame(stop, picture, seen);
    const auto image = frame ? inFormat(*frame, format) : nullptr;
    if (!image || (!taken.empty() && (image->width() != taken[0]->width() ||
                                      image->height() != taken[0]->height())))
      return nullptr;
    taken.push_back(image);
  }
  if (taken.size() == 1)
    return taken.front();
  auto mean = std::make_shared<PhImage>(taken.front()->width(),
                                        taken.front()->height(), format);
  const size_t count = mean->totalBytes();
  const int half = static_cast<int>(taken.size()) / 2;
  for (size_t p = 0; p < count; ++p) {
    int sum = 0;
    for (const auto &one : taken)
      sum += one->data()[p];
    mean->data()[p] =
        static_cast<uint8_t>((sum + half) / static_cast<int>(taken.size()));
  }
  return mean;
}

std::vector<std::shared_ptr<const PhCameraFrame>>
phNextCameraFrames(const std::stop_token &stop,
                   const std::vector<std::shared_ptr<PhCameraSensor>> &sensors,
                   double longest) {
  std::vector<uint64_t> seen;
  for (const auto &picture : sensors)
    seen.push_back(picture ? picture->frameCount() : 0);
  const auto start = Clock::now();
  std::vector<std::shared_ptr<const PhCameraFrame>> frames(sensors.size());
  while (!stop.stop_requested() && secondsSince(start) < longest) {
    bool all = true;
    for (size_t i = 0; i < sensors.size(); ++i) {
      if (!sensors[i]) {
        all = false;
        continue;
      }
      if (sensors[i]->frameCount() != seen[i])
        frames[i] = sensors[i]->latest();
      else if (!frames[i])
        all = false;
    }
    if (all)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return frames;
}
