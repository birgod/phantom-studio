#include "PhSpoutTextureResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSpoutBridge.hpp"
#include "PhSpoutReceiver.hpp"
#include "PhSpoutSenders.hpp"

#include <mutex>

struct PhSpoutTextureResource::Impl {
  // The property is set from the editor while update() runs on the render
  // path, so the receiver is swapped under this and used through a copy.
  mutable std::mutex mutex;
  std::string senderName;
  // Open only while the texture is in use: a receiver is a thread and a copy
  // per frame.
  std::shared_ptr<PhSpoutReceiver> receiver;
  uint64_t shownCount = 0;

  std::shared_ptr<PhSpoutReceiver> current() const {
    std::lock_guard lock(mutex);
    return receiver;
  }
  // Swap in `next` and hand back the one it replaces, to be let go outside the
  // lock: stopping a receiver joins its thread.
  std::shared_ptr<PhSpoutReceiver>
  replace(std::shared_ptr<PhSpoutReceiver> next) {
    std::lock_guard lock(mutex);
    // Counts are per receiver and a new one starts from nothing, which is also
    // what makes update() leave the shown frame alone until it has one.
    shownCount = 0;
    std::swap(receiver, next);
    return next;
  }
};

PhSpoutTextureResource::PhSpoutTextureResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhSpoutTextureResource::~PhSpoutTextureResource() = default;

void PhSpoutTextureResource::setSenderName(const std::string &name) {
  bool reconnect = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->senderName == name)
      return;
    _impl->senderName = name;
    reconnect = _impl->receiver != nullptr;
  }
  // The old sender goes before the new one is connected to. Its last frame
  // stays shown until the new one sends, rather than a blank between.
  if (reconnect) {
    _impl->replace(nullptr).reset();
    _impl->replace(std::make_shared<PhSpoutReceiver>(name));
  }
  notifyPropertyChanged("senderName");
}

std::string PhSpoutTextureResource::senderName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->senderName;
}

std::string PhSpoutTextureResource::senderOptions() const {
  // Newline separated: that is what the property panel splits on.
  std::string list;
  for (const auto &name : PhSpoutSenders::available()) {
    if (!list.empty())
      list += "\n";
    list += name;
  }
  return list;
}

bool PhSpoutTextureResource::isReceiving() const {
  const auto receiver = _impl->current();
  return receiver && receiver->isConnected();
}

void PhSpoutTextureResource::prepareGpuResources() {
  // Nothing to create: the receiver makes the textures and update() adopts
  // them as frames arrive.
}

void PhSpoutTextureResource::update() {
  const auto receiver = _impl->current();
  if (!receiver)
    return;
  const PhSpoutReceiver::Frame frame = receiver->latest();
  if (frame.count == 0)
    return; // nothing from this receiver yet
  {
    std::lock_guard lock(_impl->mutex);
    if (frame.count == _impl->shownCount || receiver != _impl->receiver)
      return;
    _impl->shownCount = frame.count;
  }
  adoptGpuTexture(frame.texture);
}

void PhSpoutTextureResource::onEnable() {
  // A project made with Spout textures still opens where they cannot work;
  // they just show nothing (the plugin says why once, when it loads).
  if (PhSpoutD3D11::available())
    _impl->replace(std::make_shared<PhSpoutReceiver>(senderName()));
  PhTextureResource::onEnable();
}

void PhSpoutTextureResource::onDisable() {
  _impl->replace(nullptr).reset();
  adoptGpuTexture(nullptr);
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhSpoutTextureResource>("SpoutTextureResource")
      .module("Spout")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .method("senderOptions", &PhSpoutTextureResource::senderOptions)
      .property("senderName", &PhSpoutTextureResource::senderName,
                &PhSpoutTextureResource::setSenderName)
      .meta(PhMeta::OptionsMethod, "senderOptions");
}
