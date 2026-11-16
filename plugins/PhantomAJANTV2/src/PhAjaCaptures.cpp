#include "PhAjaCaptures.hpp"

#include "PhAjaCapture.hpp"

#include <mutex>
#include <unordered_map>

namespace {

std::mutex g_mutex;
std::unordered_map<std::string, std::weak_ptr<PhAjaCapture>> g_captures;

std::string captureKey(const std::string &reference, int channel,
                       const std::string &inputSource,
                       const std::string &videoFormat,
                       const std::string &pixelFormat) {
  return reference + "\n" + std::to_string(channel) + "\n" + inputSource +
         "\n" + videoFormat + "\n" + pixelFormat;
}

} // namespace

std::shared_ptr<PhAjaCapture>
PhAjaCaptures::acquire(const std::string &deviceReference, int channel,
                       const std::string &inputSource,
                       const std::string &videoFormat,
                       const std::string &pixelFormat) {
  std::lock_guard lock(g_mutex);
  const std::string key = captureKey(deviceReference, channel, inputSource,
                                     videoFormat, pixelFormat);
  if (auto it = g_captures.find(key); it != g_captures.end())
    if (auto existing = it->second.lock())
      return existing;

  auto capture = std::make_shared<PhAjaCapture>();
  capture->setDeviceReference(deviceReference);
  capture->setChannel(channel);
  capture->setInputSource(inputSource);
  capture->setVideoFormat(videoFormat);
  capture->setPixelFormat(pixelFormat);
  if (!capture->open())
    return nullptr;
  g_captures[key] = capture;
  return capture;
}

void PhAjaCaptures::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_captures,
                [](const auto &entry) { return entry.second.expired(); });
}
