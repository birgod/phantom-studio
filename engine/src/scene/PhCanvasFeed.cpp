#include "scene/PhCanvasFeed.hpp"

#include "core/PhLease.hpp"
#include "render/PhPicturesShown.hpp"
#include "resource/texture/PhCanvasTextureResource.hpp"

#include <atomic>
#include <mutex>
#include <utility>

namespace {

// Weak, and never destroyed: as PhCameraFeed's, for the same reasons.
struct FeedRegistry {
  std::mutex mutex;
  std::vector<std::weak_ptr<PhCanvasFeed>> feeds;
};

FeedRegistry &registry() {
  static FeedRegistry *instance = new FeedRegistry;
  return *instance;
}

} // namespace

struct PhCanvasFeed::Impl {
  std::string sceneId;
  std::string canvasId;
  PhLease<PhCanvasTextureResource> texture;
  std::atomic<bool> hasFrame{false};
};

PhCanvasFeed::PhCanvasFeed(std::string sceneId, std::string canvasId)
    : _impl(std::make_unique<Impl>()) {
  _impl->sceneId = std::move(sceneId);
  _impl->canvasId = std::move(canvasId);
  _impl->texture = PhLease(std::make_shared<PhCanvasTextureResource>());
}

PhCanvasFeed::~PhCanvasFeed() = default;

const std::string &PhCanvasFeed::sceneId() const { return _impl->sceneId; }
const std::string &PhCanvasFeed::canvasId() const { return _impl->canvasId; }

PhCanvasTextureResource &PhCanvasFeed::texture() const {
  return *_impl->texture;
}

bool PhCanvasFeed::hasFrame() const { return _impl->hasFrame; }

void PhCanvasFeed::publish(std::shared_ptr<PhGpuTexture> picture) {
  if (!picture)
    return;
  _impl->texture->publish(std::move(picture), PhPicturesShown::nextPicture());
  _impl->hasFrame = true;
}

std::shared_ptr<PhCanvasFeed>
PhCanvasFeed::acquire(const std::string &sceneId, const std::string &canvasId) {
  if (sceneId.empty() || canvasId.empty())
    return nullptr;
  auto &reg = registry();
  std::lock_guard lock(reg.mutex);
  std::erase_if(reg.feeds, [](const auto &weak) { return weak.expired(); });
  for (const auto &weak : reg.feeds)
    if (auto feed = weak.lock();
        feed && feed->sceneId() == sceneId && feed->canvasId() == canvasId)
      return feed;
  auto feed = std::make_shared<PhCanvasFeed>(sceneId, canvasId);
  reg.feeds.push_back(feed);
  return feed;
}

std::vector<std::shared_ptr<PhCanvasFeed>>
PhCanvasFeed::forScene(const std::string &sceneId) {
  std::vector<std::shared_ptr<PhCanvasFeed>> out;
  auto &reg = registry();
  std::lock_guard lock(reg.mutex);
  std::erase_if(reg.feeds, [](const auto &weak) { return weak.expired(); });
  for (const auto &weak : reg.feeds)
    if (auto feed = weak.lock(); feed && feed->sceneId() == sceneId)
      out.push_back(std::move(feed));
  return out;
}
