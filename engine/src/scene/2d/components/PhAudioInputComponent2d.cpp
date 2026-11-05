#include "PhAudioInputComponent2d.hpp"
#include "PhAudioInputBridge.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhMicrophoneResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"

struct PhAudioInputComponent2d::Impl {
  // Held, not enabled: enabling the asset would start its own tap for the
  // graph, which nothing here reads. The bridge listens to the same input by
  // the asset's id.
  PhResourceClaim<PhMicrophoneResource> input;
  PhAudioInputBridge bridge;
  std::string bus;
  float volume = 1.0f;
  bool mute = true;
  bool loaded = false;
  bool active = true;
  // The asset's version the bridge was opened against.
  uint64_t opened = 0;

  void applyGain() { bridge.setGain(mute ? 0.0f : volume); }

  void close() { bridge.close(); }

  // Listen to the input as the asset describes it now.
  void open() {
    close();
    auto *resource = input.get();
    auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
    if (!loaded || !active || !resource || !server)
      return;
    opened = resource->getVersion();
    bridge.setBus(bus);
    applyGain();
    bridge.open(*server, resource->getId(), resource->getChannel(),
                resource->getChannels());
  }
};

PhAudioInputComponent2d::PhAudioInputComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->applyGain();
}

PhAudioInputComponent2d::~PhAudioInputComponent2d() = default;

void PhAudioInputComponent2d::setInput(
    PhSharedRef<PhMicrophoneResource> input) {
  if (_impl->input.shared() == input.shared())
    return;
  _impl->input.set(input.shared());
  _impl->open();
  notifyPropertyChanged("input");
}
PhSharedRef<PhMicrophoneResource> PhAudioInputComponent2d::getInput() const {
  return _impl->input.shared();
}

void PhAudioInputComponent2d::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  _impl->bridge.setBus(bus);
  notifyPropertyChanged("bus");
}
const std::string &PhAudioInputComponent2d::getBus() const {
  return _impl->bus;
}

void PhAudioInputComponent2d::setVolume(float volume) {
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  _impl->applyGain();
  notifyPropertyChanged("volume");
}
float PhAudioInputComponent2d::getVolume() const { return _impl->volume; }

void PhAudioInputComponent2d::setMute(bool mute) {
  if (_impl->mute == mute)
    return;
  _impl->mute = mute;
  _impl->applyGain();
  notifyPropertyChanged("mute");
}
bool PhAudioInputComponent2d::getMute() const { return _impl->mute; }

bool PhAudioInputComponent2d::isOpen() const { return _impl->bridge.isOpen(); }

void PhAudioInputComponent2d::onLoad() {
  _impl->loaded = true;
  _impl->open();
}

void PhAudioInputComponent2d::onUnload() {
  _impl->loaded = false;
  _impl->close();
}

void PhAudioInputComponent2d::onActiveInHierarchyChanged(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  // An inactive node is not heard, and does not hold the device either.
  _impl->open();
}

void PhAudioInputComponent2d::onUpdateContent() {
  // Which channels the input is can be changed on the asset while this is
  // listening; the bridge was shaped for what it said when it opened.
  if (auto *resource = _impl->input.get())
    if (_impl->bridge.isOpen() && resource->getVersion() != _impl->opened)
      _impl->open();
}

PH_REGISTRATION {
  PhType<PhAudioInputComponent2d>("AudioInputComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Audio Input")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property("input", &PhAudioInputComponent2d::getInput,
                &PhAudioInputComponent2d::setInput)
      .meta(PhMeta::Description,
            "The input to hear: a microphone asset, which says which channels "
            "of its device it is.")
      .property("bus", &PhAudioInputComponent2d::getBus,
                &PhAudioInputComponent2d::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("volume", &PhAudioInputComponent2d::getVolume,
                &PhAudioInputComponent2d::setVolume)
      .property("mute", &PhAudioInputComponent2d::getMute,
                &PhAudioInputComponent2d::setMute)
      .meta(PhMeta::Description,
            "On until turned off: a microphone routed to speakers in the same "
            "room is a feedback loop.")
      .readonly_property("isOpen", &PhAudioInputComponent2d::isOpen);
}
