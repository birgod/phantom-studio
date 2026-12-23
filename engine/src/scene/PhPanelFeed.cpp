#include "scene/PhPanelFeed.hpp"

#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace {

struct Feed {
  std::mutex mutex;
  struct Canvas {
    int watchers = 0;
    std::shared_ptr<const PhPanelPicture> picture;
  };
  std::unordered_map<std::string, Canvas> canvases;
};

// Never destroyed, as the board of the controls is not.
Feed &feed() {
  static Feed *instance = new Feed;
  return *instance;
}

} // namespace

bool PhPanelPicture::Control::isAs(const Control &other) const {
  return layerId == other.layerId && lookRevision == other.lookRevision &&
         look == other.look && size == other.size && opacity == other.opacity &&
         takesPointer == other.takesPointer && takesText == other.takesText &&
         isOpen == other.isOpen && text == other.text &&
         places == other.places && std::ranges::equal(place.m, other.place.m);
}

const PhPanelPicture::Control *
PhPanelPicture::find(const std::string &layerId) const {
  const auto found = std::ranges::find(controls, layerId, &Control::layerId);
  return found == controls.end() ? nullptr : &*found;
}

std::shared_ptr<const void> PhPanelFeed::watch(const std::string &canvasId) {
  Feed &all = feed();
  {
    std::lock_guard lock(all.mutex);
    ++all.canvases[canvasId].watchers;
  }
  return {static_cast<const void *>(&all), [canvasId](const void *) {
            Feed &all = feed();
            std::lock_guard lock(all.mutex);
            const auto found = all.canvases.find(canvasId);
            if (found != all.canvases.end() && --found->second.watchers <= 0)
              all.canvases.erase(found);
          }};
}

bool PhPanelFeed::isWatched(const std::string &canvasId) {
  Feed &all = feed();
  std::lock_guard lock(all.mutex);
  return all.canvases.contains(canvasId);
}

void PhPanelFeed::publish(const std::string &canvasId,
                          std::shared_ptr<const PhPanelPicture> picture) {
  Feed &all = feed();
  std::lock_guard lock(all.mutex);
  // Nobody is left who would see it.
  const auto found = all.canvases.find(canvasId);
  if (found != all.canvases.end())
    found->second.picture = std::move(picture);
}

std::shared_ptr<const PhPanelPicture>
PhPanelFeed::latest(const std::string &canvasId) {
  Feed &all = feed();
  std::lock_guard lock(all.mutex);
  const auto found = all.canvases.find(canvasId);
  return found == all.canvases.end() ? nullptr : found->second.picture;
}
