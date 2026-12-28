#include "resource/PhPictureCompressor.hpp"

#include "PhEngine.hpp"
#include "codec/3d/PhModelPictures.hpp"
#include "codec/image/PhPictureStore.hpp"
#include "core/PhActivity.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhSideBySide.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuSettings.hpp"
#include "os/PhThread.hpp"
#include "settings/PhSettingsServer.hpp"

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <queue>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

namespace {

// A smaller one is next to nothing on the GPU, and read as soon.
constexpr int kFewestPixels = 256 * 256;

// Whether it comes to be in blocks: only one of whole blocks does.
bool isWorthIt(int width, int height) {
  return width % 4 == 0 && height % 4 == 0 && width * height >= kFewestPixels;
}

struct Job {
  std::string key;
  PhPictureUse use = PhPictureUse::Color;
  // The one or the other.
  Ph3dDecodeTexture encoded;
  std::shared_ptr<const PhImage> pixels;
};

std::shared_ptr<const PhImage> pixelsOf(Job &job) {
  if (!job.pixels && phDecodeModelPicture(job.encoded))
    job.pixels = phTakePixels(job.encoded);
  return job.pixels;
}

} // namespace

struct PhPictureCompressor::Impl {
  std::atomic<bool> enabled{false};

  std::mutex mutex;
  std::condition_variable_any changed;
  std::queue<Job> jobs;
  std::set<std::string> asked; // the keys of those, and of the one it is at
  size_t done = 0;             // since there was last nothing to do
  // Last: it stops before what it uses goes.
  std::jthread worker;

  void work(const std::stop_token &stop);
  void add(Job job);
};

void PhPictureCompressor::Impl::work(const std::stop_token &stop) {
  PhThread::setCurrentThreadName("PhPictures");
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
  std::unique_ptr<PhActivity> activity;
  while (true) {
    Job job;
    {
      std::unique_lock lock(mutex);
      if (jobs.empty()) {
        activity.reset();
        done = 0;
      }
      if (!changed.wait(lock, stop, [this] { return !jobs.empty(); }))
        return;
      if (!activity)
        activity = std::make_unique<PhActivity>("Compressing textures");
      activity->setPart(static_cast<double>(done) /
                        static_cast<double>(done + jobs.size()));
      job = std::move(jobs.front());
      jobs.pop();
    }
    if (stop.stop_requested())
      return;
    try {
      if (const auto pixels = pixelsOf(job))
        if (const auto made = phCompressPicture(pixels, job.use, stop))
          phKeepPicture(job.key, *made);
    } catch (const std::exception &error) {
      PH_LOG_WARN("A texture could not be compressed: {}", error.what());
    }
    {
      const std::lock_guard lock(mutex);
      asked.erase(job.key);
      ++done;
    }
    changed.notify_all();
  }
}

void PhPictureCompressor::Impl::add(Job job) {
  {
    const std::lock_guard lock(mutex);
    if (!asked.insert(job.key).second)
      return;
    jobs.push(std::move(job));
    if (!worker.joinable())
      worker = std::jthread([this](std::stop_token stop) { work(stop); });
  }
  changed.notify_all();
}

PhPictureCompressor::PhPictureCompressor() : _impl(std::make_unique<Impl>()) {}
PhPictureCompressor::~PhPictureCompressor() { stop(); }

void PhPictureCompressor::setEnabled(bool enabled) { _impl->enabled = enabled; }

bool PhPictureCompressor::isEnabled() const {
  if (!_impl->enabled)
    return false;
  if (const auto *settings = PhSettingsServer::section<PhGpuSettings>();
      settings && !settings->compressTextures)
    return false;
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto *device = gpu ? gpu->device() : nullptr;
  return device &&
         device->supportsTextureFormat(PhGpuTextureFormat::BC7_RGBA) &&
         device->supportsTextureFormat(PhGpuTextureFormat::BC5_RG);
}

void PhPictureCompressor::prepare(
    Ph3dDecodeResult &model,
    const std::vector<std::optional<PhPictureUse>> &uses) {
  phSideBySide(model.textures.size(), [&](size_t i) {
    Ph3dDecodeTexture &texture = model.textures[i];
    if (texture.picture)
      return;
    const auto use = i < uses.size() ? uses[i] : std::nullopt;
    Job job;
    if (texture.encoded.size() > 0) {
      if (use) {
        job.key =
            phPictureKey(texture.encoded.data(), texture.encoded.size(), *use);
        texture.picture = phReadKeptPicture(job.key);
        if (texture.picture) {
          texture.encoded = PhByteArray();
          return;
        }
        job.encoded.encoded = texture.encoded;
      }
      if (!phDecodeModelPicture(texture)) {
        PH_LOG_WARN("The picture '{}' of a model could not be read",
                    texture.name.substr(0, 128));
        return;
      }
      if (!use || !isWorthIt(texture.width, texture.height))
        return;
    } else {
      if (!use || !isWorthIt(texture.width, texture.height))
        return;
      const auto pixels = phTakePixels(texture);
      if (!pixels)
        return;
      job.key = phPictureKey(*pixels, *use);
      texture.picture = phReadKeptPicture(job.key);
      if (texture.picture)
        return;
      texture.picture = pixels;
      job.pixels = pixels;
    }
    job.use = *use;
    _impl->add(std::move(job));
  });
}

bool PhPictureCompressor::waitUntilDone(std::chrono::milliseconds timeout) {
  std::unique_lock lock(_impl->mutex);
  return _impl->changed.wait_for(lock, timeout,
                                 [this] { return _impl->asked.empty(); });
}

void PhPictureCompressor::stop() {
  std::jthread worker;
  {
    const std::lock_guard lock(_impl->mutex);
    worker = std::move(_impl->worker);
    _impl->jobs = {};
  }
  if (worker.joinable()) {
    worker.request_stop();
    worker.join();
  }
  const std::lock_guard lock(_impl->mutex);
  _impl->jobs = {};
  _impl->asked.clear();
  _impl->done = 0;
}
