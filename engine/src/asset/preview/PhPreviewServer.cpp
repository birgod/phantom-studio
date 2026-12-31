#include "asset/preview/PhPreviewServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "asset/preview/PhAnimationPreviewProvider.hpp"
#include "asset/preview/PhAudioPreviewProvider.hpp"
#include "asset/preview/PhFontPreviewProvider.hpp"
#include "asset/preview/PhGeometryGraphPreviewProvider.hpp"
#include "asset/preview/PhImagePreviewProvider.hpp"
#include "asset/preview/PhLayerShaderPreviewProvider.hpp"
#include "asset/preview/PhLensPreviewProvider.hpp"
#include "asset/preview/PhLottiePreviewProvider.hpp"
#include "asset/preview/PhMaterialPreviewProvider.hpp"
#include "asset/preview/PhMediaPreviewProvider.hpp"
#include "asset/preview/PhMediaTexturePreviewProvider.hpp"
#include "asset/preview/PhParticlePreviewProvider.hpp"
#include "asset/preview/PhPreviewProvider.hpp"
#include "asset/preview/PhScene3dPreviewProvider.hpp"
#include "asset/preview/PhSceneCompositePreviewProvider.hpp"
#include "asset/preview/PhScenePreviewProvider.hpp"
#include "asset/preview/PhSubResourcePreviewProvider.hpp"
#include "asset/preview/PhSvgPreviewProvider.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeHandlerRegistry.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char *kCacheDir = "cache://thumbnails/v1";

// The provider version is part of the file name, so bumping a provider makes
// its old images unreachable (and sweepable) instead of served stale.
fs::path cacheFile(const std::string &assetId, int size, uint32_t version) {
  return PhFilePath::resolve(kCacheDir) /
         PhFilePath::fromUtf8(assetId + "_" + std::to_string(size) + "_v" +
                              std::to_string(version) + ".png");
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
  if (image->lightCurve() ||
      (format != PhPixelFormat::R8 && format != PhPixelFormat::RGB8 &&
       format != PhPixelFormat::RGBA8))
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
std::string writeCache(const std::string &assetId, int size, uint32_t version,
                       std::shared_ptr<const PhImage> image) {
  auto fitted = fitForEncode(std::move(image), size);
  if (!fitted || !fitted->isValid())
    return {};
  const fs::path path = cacheFile(assetId, size, version);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (!PhWriteImage(PhFilePath::toUtf8(path), *fitted))
    return {};
  return PhFilePath::toUtf8(path);
}

} // namespace

struct PhPreviewServer::Impl {
  struct Job {
    PhAsset asset;
    std::string sourcePath;
    int size = 0;
    std::vector<Callback> callbacks;
  };

  PhTypeHandlerRegistry<std::shared_ptr<PhPreviewProvider>> providers;
  std::shared_ptr<PhPreviewProvider> subResourceProvider;
  std::jthread worker;
  std::mutex mutex;
  std::condition_variable condition;
  std::deque<Job> jobs;
  std::deque<Job> mainThreadJobs;
  bool workerStarted = false;
  bool stopping = false;

  PhPreviewProvider *findProvider(const PhAsset &asset) const {
    // A container subresource is identified by its composite id, not by its
    // type, so it is resolved before the type-bound providers.
    if (subResourceProvider && PhSubAsset::isSubAsset(asset.id) &&
        subResourceProvider->handles(asset))
      return subResourceProvider.get();
    const auto *provider = providers.find(asset.typeName);
    return provider && (*provider)->handles(asset) ? provider->get() : nullptr;
  }

  uint32_t versionFor(const PhAsset &asset) const {
    PhPreviewProvider *provider = findProvider(asset);
    return provider ? provider->version() : 1;
  }

  std::string generateNow(const Job &job) {
    PhPreviewProvider *provider = findProvider(job.asset);
    if (!provider)
      return {};
    return writeCache(job.asset.id, job.size, provider->version(),
                      provider->generate(job.asset, job.sourcePath, job.size));
  }

  void run() {
    PhThread::setCurrentThreadName("PhPreview");
    // A thumbnail is never urgent, and rendering one must not come at the cost
    // of a frame that is. Lowering is also the only priority change a desktop
    // Linux grants, which makes this the lever that works (see PhThread).
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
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

PhPreviewServer::PhPreviewServer() : _impl(std::make_unique<Impl>()) {}

PhPreviewServer::~PhPreviewServer() { finalize(); }

bool PhPreviewServer::initialize() {
  registerSubResourceProvider(std::make_shared<PhSubResourcePreviewProvider>());
  registerProvider("ImageTextureResource",
                   std::make_shared<PhImagePreviewProvider>());
  registerProvider("MediaTextureResource",
                   std::make_shared<PhMediaTexturePreviewProvider>());
  registerProvider("MovieResource", std::make_shared<PhMediaPreviewProvider>());
  registerProvider("FontResource", std::make_shared<PhFontPreviewProvider>());
  registerProvider("AnimationClipResource",
                   std::make_shared<PhAnimationPreviewProvider>());
  registerProvider("AudioClipResource",
                   std::make_shared<PhAudioPreviewProvider>());
  registerProvider("SceneContainer3dResource",
                   std::make_shared<PhScene3dPreviewProvider>());
  registerProvider("Material3dResource",
                   std::make_shared<PhMaterialPreviewProvider>());
  registerProvider("ShaderGraphResource",
                   std::make_shared<PhMaterialPreviewProvider>());
  for (const char *shader : {"LayerShaderResource", "GlslShaderResource"})
    registerProvider(shader, std::make_shared<PhLayerShaderPreviewProvider>());
  registerProvider("ParticleGraphResource",
                   std::make_shared<PhParticlePreviewProvider>());
  registerProvider("ParticleResource",
                   std::make_shared<PhParticlePreviewProvider>());
  registerProvider("GeometryGraphResource",
                   std::make_shared<PhGeometryGraphPreviewProvider>());
  registerProvider("LensResource", std::make_shared<PhLensPreviewProvider>());
  registerProvider("SvgResource", std::make_shared<PhSvgPreviewProvider>());
  registerProvider("LottieResource",
                   std::make_shared<PhLottiePreviewProvider>());
  registerProvider("Scene3d", std::make_shared<PhScenePreviewProvider>());
  registerProvider("SceneComposite",
                   std::make_shared<PhSceneCompositePreviewProvider>());
  return true;
}

void PhPreviewServer::finalize() {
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

void PhPreviewServer::registerProvider(
    const std::string &typeName, std::shared_ptr<PhPreviewProvider> provider) {
  if (!provider || typeName.empty())
    return;
  std::lock_guard lock(_impl->mutex);
  _impl->providers.bind(typeName, std::move(provider));
}

void PhPreviewServer::registerSubResourceProvider(
    std::shared_ptr<PhPreviewProvider> provider) {
  std::lock_guard lock(_impl->mutex);
  _impl->subResourceProvider = std::move(provider);
}

bool PhPreviewServer::supports(const PhAsset &asset) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->findProvider(asset) != nullptr;
}

std::string PhPreviewServer::previewSurfaceFor(const PhAsset &asset) const {
  {
    std::lock_guard lock(_impl->mutex);
    if (PhPreviewProvider *provider = _impl->findProvider(asset))
      if (std::string surface = provider->surface(); !surface.empty())
        return surface;
  }
  const std::string &declared = PhAssetTypes::describe(asset.typeName).preview;
  return declared.empty() ? std::string("image") : declared;
}

std::string PhPreviewServer::cachedPath(const PhAsset &asset, int size) const {
  if (asset.id.empty())
    return {};
  const std::string source = PhAssetServer::resolveSource(asset);
  if (source.empty())
    return {};
  uint32_t version = 1;
  {
    std::lock_guard lock(_impl->mutex);
    version = _impl->versionFor(asset);
  }
  const fs::path path = cacheFile(asset.id, size, version);
  if (!isFresh(path, PhFilePath::fromUtf8(source)))
    return {};
  return PhFilePath::toUtf8(path);
}

std::string PhPreviewServer::requestThumbnail(const PhAsset &asset, int size,
                                              Callback onReady) {
  const std::string cached = cachedPath(asset, size);
  if (!cached.empty())
    return cached;
  const std::string source = PhAssetServer::resolveSource(asset);
  std::error_code ec;
  if (source.empty() || !fs::is_regular_file(PhFilePath::fromUtf8(source), ec))
    return {};

  std::lock_guard lock(_impl->mutex);
  PhPreviewProvider *provider = _impl->findProvider(asset);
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
    PhEngine::instance().wake();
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

std::shared_ptr<PhImage> PhPreviewServer::thumbnail(const std::string &ref,
                                                    int size) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    throw std::runtime_error("asset server unavailable");
  const std::string base = PhSubAsset::ownerOf(ref);
  const PhAsset *owner = assets->findById(base);
  if (!owner)
    owner = assets->findByPath(base);
  if (!owner)
    throw std::runtime_error("asset not found: " + ref);
  PhAsset asset = *owner;
  if (PhSubAsset::isSubAsset(ref)) {
    // A sub-resource is previewed by its global id, from its owner's source.
    asset.id = PhSubAsset::makeId(owner->id, PhSubAsset::localOf(ref));
    asset.typeName.clear();
  }
  if (!supports(asset))
    throw std::runtime_error("no preview for " + ref);
  const std::string path = generateThumbnail(asset, std::clamp(size, 16, 1024));
  auto image = std::make_shared<PhImage>();
  if (path.empty() || !PhReadImage(path, *image))
    throw std::runtime_error("the preview of " + ref + " could not be made");
  return image;
}

std::string PhPreviewServer::generateThumbnail(const PhAsset &asset, int size) {
  const std::string cached = cachedPath(asset, size);
  if (!cached.empty())
    return cached;
  Impl::Job job;
  job.asset = asset;
  job.sourcePath = PhAssetServer::resolveSource(asset);
  job.size = size;
  return _impl->generateNow(job);
}

void PhPreviewServer::update() {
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

bool PhPreviewServer::storeThumbnail(const PhAsset &asset, int size,
                                     std::shared_ptr<const PhImage> image) {
  if (asset.id.empty())
    return false;
  uint32_t version = 1;
  {
    std::lock_guard lock(_impl->mutex);
    version = _impl->versionFor(asset);
  }
  return !writeCache(asset.id, size, version, std::move(image)).empty();
}

void PhPreviewServer::invalidate(const std::string &assetId) {
  if (assetId.empty())
    return;
  const std::string prefix = assetId + "_";
  std::error_code ec;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(kCacheDir), ec))
    if (PhFilePath::toUtf8(entry.path().filename()).starts_with(prefix))
      fs::remove(entry.path(), ec);
}

int PhPreviewServer::sweepCache(
    const std::unordered_set<std::string> &validAssetIds) {
  std::error_code ec;
  int removed = 0;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(kCacheDir), ec)) {
    if (!entry.is_regular_file(ec))
      continue;
    const std::string name = PhFilePath::toUtf8(entry.path().filename());
    // "<assetId>_<size>_v<version>.png": strip ".png", then the trailing
    // "_v<digits>" and "_<digits>".
    if (!name.ends_with(".png"))
      continue;
    std::string stem = name.substr(0, name.size() - 4);
    const size_t vs = stem.rfind("_v");
    if (vs == std::string::npos ||
        stem.find_first_not_of("0123456789", vs + 2) != std::string::npos)
      continue;
    stem = stem.substr(0, vs);
    const size_t us = stem.rfind('_');
    if (us == std::string::npos)
      continue;
    const std::string sizePart = stem.substr(us + 1);
    if (sizePart.empty() ||
        sizePart.find_first_not_of("0123456789") != std::string::npos)
      continue;
    // A subresource id ("<owner>#...") follows its owner asset.
    const std::string base = PhSubAsset::ownerOf(stem.substr(0, us));
    if (validAssetIds.count(base) == 0) {
      fs::remove(entry.path(), ec);
      ++removed;
    }
  }
  return removed;
}

PH_REGISTRATION {
  PhType<PhPreviewServer>("PreviewServer")
      .module("Asset")
      .base<PhSubsystem>()
      .method("update", &PhPreviewServer::update)
      .meta(PhMeta::Internal)
      .method("invalidate", &PhPreviewServer::invalidate)
      .params({"assetId"})
      .method("thumbnail", &PhPreviewServer::thumbnail)
      .meta(PhMeta::ReadOnly)
      .params({"asset", "size"})
      .defaults({256})
      .meta(PhMeta::Description,
            "An asset's preview as an image, to see what it is. asset: an id "
            "or project path, optionally '#<sub>' for a 3D model's mesh, "
            "material or texture; size in px.");
}
