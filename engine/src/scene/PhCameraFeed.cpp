#include "scene/PhCameraFeed.hpp"

#include "core/PhLease.hpp"
#include "render/PhViewPasses.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>

namespace {

// Weak, so a feed nobody holds any more is simply not drawn; pruned whenever
// the list is walked.
struct FeedRegistry {
  std::mutex mutex;
  std::vector<std::weak_ptr<PhCameraFeed>> feeds;
};

// Both never destroyed, like PhSceneBoard's: a runtime forgets its cameras
// from its destructor, and a feed releases itself from wherever its last
// holder goes -- either can come after statics are torn down at exit.
FeedRegistry &registry() {
  static FeedRegistry *instance = new FeedRegistry;
  return *instance;
}

// Its own lock, taken for nothing but the copy in or out: whoever reads it may
// be holding any other lock at the time.
struct CameraRegistry {
  std::mutex mutex;
  std::vector<PhCameraFeedSource> cameras;
};

CameraRegistry &cameraRegistry() {
  static CameraRegistry *instance = new CameraRegistry;
  return *instance;
}

} // namespace

struct PhCameraFeed::Impl {
  std::string sceneId;
  std::string cameraId;
  int width = 0;
  int height = 0;
  PhCameraFeedPicture picture;
  PhLease<PhRenderTextureResource> texture;
  std::unique_ptr<PhViewPasses> passes;
  std::atomic<uint64_t> frames{0};
};

PhCameraFeed::PhCameraFeed(std::string sceneId, std::string cameraId, int width,
                           int height, PhCameraFeedPicture picture)
    : _impl(std::make_unique<Impl>()) {
  _impl->sceneId = std::move(sceneId);
  _impl->cameraId = std::move(cameraId);
  _impl->width = width;
  _impl->height = height;
  _impl->picture = picture;
  auto texture = std::make_shared<PhRenderTextureResource>();
  texture->setSize(width, height);
  if (picture.light)
    texture->setFormat(PhRenderTextureFormat::RGBA16F);
  _impl->texture = PhLease(std::move(texture));
  if (picture.passes)
    _impl->passes = std::make_unique<PhViewPasses>();
}

// Last out, whichever thread that is: the scene holds its feeds only for the
// pass that draws them, so nothing is drawing into the texture by now.
PhCameraFeed::~PhCameraFeed() = default;

const std::string &PhCameraFeed::sceneId() const { return _impl->sceneId; }
const std::string &PhCameraFeed::cameraId() const { return _impl->cameraId; }
int PhCameraFeed::width() const { return _impl->width; }
int PhCameraFeed::height() const { return _impl->height; }
PhCameraFeedPicture PhCameraFeed::picture() const { return _impl->picture; }

PhRenderTextureResource &PhCameraFeed::texture() const {
  return *_impl->texture;
}

PhViewPasses *PhCameraFeed::passes() const { return _impl->passes.get(); }

bool PhCameraFeed::hasFrame() const { return _impl->frames.load() > 0; }
void PhCameraFeed::markFrame() { ++_impl->frames; }
uint64_t PhCameraFeed::frameCount() const { return _impl->frames.load(); }

std::shared_ptr<PhCameraFeed>
PhCameraFeed::acquire(const std::string &sceneId, const std::string &cameraId,
                      int width, int height, PhCameraFeedPicture picture) {
  if (sceneId.empty() || cameraId.empty() || width <= 0 || height <= 0)
    return nullptr;
  auto &reg = registry();
  std::lock_guard lock(reg.mutex);
  std::erase_if(reg.feeds, [](const auto &weak) { return weak.expired(); });
  for (const auto &weak : reg.feeds)
    if (auto feed = weak.lock();
        feed && feed->sceneId() == sceneId && feed->cameraId() == cameraId &&
        feed->width() == width && feed->height() == height &&
        feed->picture() == picture)
      return feed;
  auto feed =
      std::make_shared<PhCameraFeed>(sceneId, cameraId, width, height, picture);
  reg.feeds.push_back(feed);
  return feed;
}

std::vector<std::shared_ptr<PhCameraFeed>>
PhCameraFeed::forScene(const std::string &sceneId) {
  std::vector<std::shared_ptr<PhCameraFeed>> out;
  auto &reg = registry();
  std::lock_guard lock(reg.mutex);
  std::erase_if(reg.feeds, [](const auto &weak) { return weak.expired(); });
  for (const auto &weak : reg.feeds)
    if (auto feed = weak.lock(); feed && feed->sceneId() == sceneId)
      out.push_back(std::move(feed));
  return out;
}

void PhCameraFeed::publishCameras(const std::string &sceneId,
                                  std::vector<PhCameraFeedSource> cameras) {
  auto &reg = cameraRegistry();
  std::lock_guard lock(reg.mutex);
  std::erase_if(reg.cameras, [&](const PhCameraFeedSource &camera) {
    return camera.sceneId == sceneId;
  });
  for (auto &camera : cameras)
    reg.cameras.push_back(std::move(camera));
}

void PhCameraFeed::forgetScene(const std::string &sceneId) {
  publishCameras(sceneId, {});
}

std::vector<PhCameraFeedSource> PhCameraFeed::availableCameras() {
  auto &reg = cameraRegistry();
  std::lock_guard lock(reg.mutex);
  return reg.cameras;
}

std::optional<PhCameraFeedSource>
PhCameraFeed::findCamera(const std::string &id) {
  if (id.empty())
    return std::nullopt;
  auto &reg = cameraRegistry();
  std::lock_guard lock(reg.mutex);
  for (const auto &camera : reg.cameras)
    if (camera.cameraId == id || camera.nodeId == id)
      return camera;
  return std::nullopt;
}
