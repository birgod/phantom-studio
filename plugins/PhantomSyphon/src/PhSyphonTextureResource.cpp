#include "PhSyphonTextureResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSyphonReceiver.hpp"
#include "PhSyphonServers.hpp"
#include "PhSyphonSurface.hpp"

#include <mutex>

struct PhSyphonTextureResource::Impl {
  // The property is set from the editor while update() runs on the render
  // path, so the receiver is swapped under this and used through a copy.
  mutable std::mutex mutex;
  std::string serverName;
  // Open only while the texture is in use: a receiver is a thread and a
  // connection to the server.
  std::shared_ptr<PhSyphonReceiver> receiver;
  uint64_t shownCount = 0;

  std::shared_ptr<PhSyphonReceiver> current() const {
    std::lock_guard lock(mutex);
    return receiver;
  }
  // Swap in `next` and hand back the one it replaces, to be let go outside the
  // lock: stopping a receiver joins its thread.
  std::shared_ptr<PhSyphonReceiver>
  replace(std::shared_ptr<PhSyphonReceiver> next) {
    std::lock_guard lock(mutex);
    // Counts are per receiver and a new one starts from nothing, which is also
    // what makes update() leave the shown frame alone until it has one.
    shownCount = 0;
    std::swap(receiver, next);
    return next;
  }
};

PhSyphonTextureResource::PhSyphonTextureResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhSyphonTextureResource::~PhSyphonTextureResource() = default;

void PhSyphonTextureResource::setServerName(const std::string &name) {
  bool reconnect = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->serverName == name)
      return;
    _impl->serverName = name;
    reconnect = _impl->receiver != nullptr;
  }
  // The old server goes before the new one is connected to. Its last frame
  // stays shown until the new one sends, rather than a blank between.
  if (reconnect) {
    _impl->replace(nullptr).reset();
    _impl->replace(std::make_shared<PhSyphonReceiver>(name));
  }
  notifyPropertyChanged("serverName");
}

std::string PhSyphonTextureResource::serverName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serverName;
}

std::string PhSyphonTextureResource::serverOptions() const {
  // Newline separated: that is what the property panel splits on.
  std::string list;
  for (const auto &server : PhSyphonServers::available()) {
    if (!list.empty())
      list += "\n";
    list += server.displayName();
  }
  return list;
}

bool PhSyphonTextureResource::isReceiving() const {
  const auto receiver = _impl->current();
  return receiver && receiver->isConnected();
}

void PhSyphonTextureResource::prepareGpuResources() {
  // Nothing to create: the receiver opens the server's surface and update()
  // adopts it as frames arrive.
}

void PhSyphonTextureResource::update() {
  const auto receiver = _impl->current();
  if (!receiver)
    return;
  const PhSyphonReceiver::Frame frame = receiver->latest();
  if (frame.count == 0)
    return; // nothing from this receiver yet
  {
    std::lock_guard lock(_impl->mutex);
    if (frame.count == _impl->shownCount || receiver != _impl->receiver)
      return;
    _impl->shownCount = frame.count;
  }
  // The same texture frame after frame, for the most part: the surface is where
  // the server draws, and adopting it again changes nothing. A new one comes
  // with a new surface. The scene sees each frame because isLive() keeps it
  // redrawing.
  adoptGpuTexture(frame.texture);
}

void PhSyphonTextureResource::onEnable() {
  // A project made with Syphon textures still opens where they cannot work;
  // they just show nothing (the plugin says why once, when it loads).
  if (PhSyphonSurface::available())
    _impl->replace(std::make_shared<PhSyphonReceiver>(serverName()));
  PhTextureResource::onEnable();
}

void PhSyphonTextureResource::onDisable() {
  _impl->replace(nullptr).reset();
  adoptGpuTexture(nullptr);
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhSyphonTextureResource>("SyphonTextureResource")
      .module("Syphon")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .method("serverOptions", &PhSyphonTextureResource::serverOptions)
      .property("serverName", &PhSyphonTextureResource::serverName,
                &PhSyphonTextureResource::setServerName)
      .meta(PhMeta::OptionsMethod, "serverOptions");
}
