#include "PhThumbnailServer.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhAudioThumbnailProvider.hpp"
#include "PhFilePath.hpp"
#include "PhFontThumbnailProvider.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhImageThumbnailProvider.hpp"
#include "PhMaterialThumbnailProvider.hpp"
#include "PhMediaThumbnailProvider.hpp"
#include "PhScene2dThumbnailProvider.hpp"
#include "PhScene3dThumbnailProvider.hpp"
#include "PhSceneThumbnailProvider.hpp"
#include "PhSubResourceThumbnailProvider.hpp"
#include "PhThread.hpp"
#include "PhThumbnailProvider.hpp"
#include "PhTypeHandlerRegistry.hpp"
#include "PhVideoTextureThumbnailProvider.hpp"
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char *kCacheDir = "cache://thumbnails/v1";

fs::path cacheFile(const std::string &assetId, int size) {
  return PhFilePath::resolve(kCacheDir) /
         PhFilePath::fromUtf8(assetId + "_" + std::to_string(size) + ".png");
}

bool isFresh(const fs::path &cachePath, const fs::path &sourcePath) {
  std::error_code ec;
  const auto cacheTime = fs::last_write_time(cachePath, ec);
  if (ec)
    return false;
  const auto sourceTime = fs::last_write_time(sourcePath, ec);
  if (ec)
    return false;
  return cacheTime >= sourceTime;
}

// Fit into a size x size box (never upscale) and normalize to a PNG-friendly
// format.
std::shared_ptr<const PhImage>
fitForEncode(std::shared_ptr<const PhImage> image, int size) {
  if (!image || !image->isValid())
    return nullptr;
  const PhPixelFormat format = image->format();
  if (format != PhPixelFormat::R8 && format != PhPixelFormat::RGB8 &&
      format != PhPixelFormat::RGBA8)
    image = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
  if (!image)
    return nullptr;
  const int w = image->width();
  const int h = image->height();
  if (w <= size && h <= size)
    return image;
  const int tw = w >= h ? size : std::max(1, w * size / h);
  const int th = h >= w ? size : std::max(1, h * size / w);
  return PhImageOps::resize(*image, tw, th);
}

// Fit + encode into the cache file; returns the written path (empty on
// failure).
std::string writeCache(const std::string &assetId, int size,
                       std::shared_ptr<const PhImage> image) {
  auto fitted = fitForEncode(std::move(image), size);
  if (!fitted || !fitted->isValid())
    return {};
  const fs::path path = cacheFile(assetId, size);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (!fitted->save(PhFilePath::toUtf8(path).c_str()))
    return {};
  return PhFilePath::toUtf8(path);
}

} // namespace

struct PhThumbnailServer::Impl {
  struct Job {
    PhAsset asset;
    std::string sourcePath;
    int size = 0;
    std::vector<Callback> callbacks;
  };

  PhTypeHandlerRegistry<std::shared_ptr<PhThumbnailProvider>> providers;
  std::shared_ptr<PhThumbnailProvider> subResourceProvider;
  std::jthread worker;
  std::mutex mutex;
  std::condition_variable condition;
  std::deque<Job> jobs;
  std::deque<Job> mainThreadJobs;
  bool workerStarted = false;
  bool stopping = false;

  PhThumbnailProvider *findProvider(const PhAsset &asset) const {
    // A container subresource is identified by its composite id, not by its
    // type, so it is resolved before the type-bound providers.
    if (subResourceProvider && asset.id.find('#') != std::string::npos)
      return subResourceProvider.get();
    const auto *provider = providers.find(asset.typeName);
    return provider ? provider->get() : nullptr;
  }

  std::string generateNow(const Job &job) {
    PhThumbnailProvider *provider = findProvider(job.asset);
    if (!provider)
      return {};
    return writeCache(job.asset.id, job.size,
                      provider->generate(job.asset, job.sourcePath, job.size));
  }

  void run() {
    PhThread::setCurrentThreadName("PhThumbnail");
    for (;;) {
      Job job;
      {
        std::unique_lock lock(mutex);
        condition.wait(lock, [this] { return stopping || !jobs.empty(); });
        if (stopping)
          return;
        job = std::move(jobs.front());
        jobs.pop_front();
      }
      const std::string path = generateNow(job);
      for (const auto &callback : job.callbacks)
        if (callback)
          callback(path);
    }
  }
};

PhThumbnailServer::PhThumbnailServer() : _impl(std::make_unique<Impl>()) {}

PhThumbnailServer::~PhThumbnailServer() { finalize(); }

bool PhThumbnailServer::initialize() {
  registerSubResourceProvider(
      std::make_shared<PhSubResourceThumbnailProvider>());
  registerProvider("PhImageTextureResource",
                   std::make_shared<PhImageThumbnailProvider>());
  registerProvider("PhVideoTextureResource",
                   std::make_shared<PhVideoTextureThumbnailProvider>());
  registerProvider("PhMediaSourceResource",
                   std::make_shared<PhMediaThumbnailProvider>());
  registerProvider("PhFontResource",
                   std::make_shared<PhFontThumbnailProvider>());
  registerProvider("PhAudioClipResource",
                   std::make_shared<PhAudioThumbnailProvider>());
  registerProvider("PhSceneContainer3dResource",
                   std::make_shared<PhScene3dThumbnailProvider>());
  registerProvider("PhMaterial3dResource",
                   std::make_shared<PhMaterialThumbnailProvider>());
  registerProvider("PhScene3d", std::make_shared<PhSceneThumbnailProvider>());
  registerProvider("PhScene2d", std::make_shared<PhScene2dThumbnailProvider>());
  return true;
}

void PhThumbnailServer::finalize() {
  if (!_impl)
    return;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->stopping = true;
    _impl->jobs.clear();
    _impl->mainThreadJobs.clear();
  }
  _impl->condition.notify_all();
  if (_impl->worker.joinable())
    _impl->worker.join();
  _impl->workerStarted = false;
  _impl->stopping = false;
  _impl->providers.clear();
  _impl->subResourceProvider.reset();
}

void PhThumbnailServer::registerProvider(
    const std::string &typeName,
    std::shared_ptr<PhThumbnailProvider> provider) {
  if (!provider || typeName.empty())
    return;
  std::lock_guard lock(_impl->mutex);
  _impl->providers.bind(typeName, std::move(provider));
}

void PhThumbnailServer::registerSubResourceProvider(
    std::shared_ptr<PhThumbnailProvider> provider) {
  std::lock_guard lock(_impl->mutex);
  _impl->subResourceProvider = std::move(provider);
}

bool PhThumbnailServer::supports(const PhAsset &asset) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->findProvider(asset) != nullptr;
}

std::string PhThumbnailServer::cachedPath(const PhAsset &asset,
                                          int size) const {
  if (asset.id.empty())
    return {};
  const std::string source = PhAssetServer::resolveSource(asset);
  if (source.empty())
    return {};
  const fs::path path = cacheFile(asset.id, size);
  if (!isFresh(path, PhFilePath::fromUtf8(source)))
    return {};
  return PhFilePath::toUtf8(path);
}

std::string PhThumbnailServer::requestThumbnail(const PhAsset &asset, int size,
                                                Callback onReady) {
  const std::string cached = cachedPath(asset, size);
  if (!cached.empty())
    return cached;
  const std::string source = PhAssetServer::resolveSource(asset);
  std::error_code ec;
  if (source.empty() || !fs::is_regular_file(PhFilePath::fromUtf8(source), ec))
    return {};

  std::lock_guard lock(_impl->mutex);
  PhThumbnailProvider *provider = _impl->findProvider(asset);
  if (_impl->stopping || !provider)
    return {};
  for (auto *queue : {&_impl->jobs, &_impl->mainThreadJobs}) {
    for (auto &job : *queue) {
      if (job.asset.id == asset.id && job.size == size) {
        if (onReady)
          job.callbacks.push_back(std::move(onReady));
        return {};
      }
    }
  }
  Impl::Job job;
  job.asset = asset;
  job.sourcePath = source;
  job.size = size;
  if (onReady)
    job.callbacks.push_back(std::move(onReady));
  if (provider->needsMainThread()) {
    // Drained by update() on the engine loop; shared-resource providers are
    // not safe on the worker.
    _impl->mainThreadJobs.push_back(std::move(job));
    return {};
  }
  _impl->jobs.push_back(std::move(job));
  if (!_impl->workerStarted) {
    _impl->workerStarted = true;
    _impl->worker = std::jthread([this] { _impl->run(); });
  }
  _impl->condition.notify_one();
  return {};
}

std::string PhThumbnailServer::generateThumbnail(const PhAsset &asset,
                                                 int size) {
  const std::string cached = cachedPath(asset, size);
  if (!cached.empty())
    return cached;
  Impl::Job job;
  job.asset = asset;
  job.sourcePath = PhAssetServer::resolveSource(asset);
  job.size = size;
  return _impl->generateNow(job);
}

void PhThumbnailServer::update() {
  Impl::Job job;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->stopping || _impl->mainThreadJobs.empty())
      return;
    job = std::move(_impl->mainThreadJobs.front());
    _impl->mainThreadJobs.pop_front();
  }
  const std::string path = _impl->generateNow(job);
  for (const auto &callback : job.callbacks)
    if (callback)
      callback(path);
}

bool PhThumbnailServer::storeThumbnail(const PhAsset &asset, int size,
                                       std::shared_ptr<const PhImage> image) {
  if (asset.id.empty())
    return false;
  return !writeCache(asset.id, size, std::move(image)).empty();
}

void PhThumbnailServer::invalidate(const std::string &assetId) {
  if (assetId.empty())
    return;
  const std::string prefix = assetId + "_";
  std::error_code ec;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(kCacheDir), ec))
    if (PhFilePath::toUtf8(entry.path().filename()).starts_with(prefix))
      fs::remove(entry.path(), ec);
}

int PhThumbnailServer::sweepCache(
    const std::unordered_set<std::string> &validAssetIds) {
  std::error_code ec;
  int removed = 0;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(kCacheDir), ec)) {
    if (!entry.is_regular_file(ec))
      continue;
    const std::string name = PhFilePath::toUtf8(entry.path().filename());
    // "<assetId>_<size>.png": strip ".png", then the trailing "_<digits>".
    if (!name.ends_with(".png"))
      continue;
    std::string stem = name.substr(0, name.size() - 4);
    const size_t us = stem.rfind('_');
    if (us == std::string::npos)
      continue;
    const std::string sizePart = stem.substr(us + 1);
    if (sizePart.empty() ||
        sizePart.find_first_not_of("0123456789") != std::string::npos)
      continue;
    // A subresource id ("<owner>#...") follows its owner asset.
    const std::string id = stem.substr(0, us);
    const std::string base = id.substr(0, id.find('#'));
    if (validAssetIds.count(base) == 0) {
      fs::remove(entry.path(), ec);
      ++removed;
    }
  }
  return removed;
}
