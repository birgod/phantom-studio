#include "scene/composite/components/PhAudioInputLayerComponent.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioInputBridge.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhMicrophoneResource.hpp"

struct PhAudioInputLayerComponent::Impl {
  // Held, not enabled: enabling the asset would start its own tap for the
  // graph, which nothing here reads. The bridge listens to the same input by
  // the asset's id.
  PhRef<PhMicrophoneResource> input;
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
    auto *server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    if (!loaded || !active || !resource || !server)
      return;
    opened = resource->getVersion();
    bridge.setBus(bus);
    applyGain();
    bridge.open(*server, resource->getId(), resource->getChannel(),
                resource->getChannels());
  }
};

PhAudioInputLayerComponent::PhAudioInputLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  _impl->applyGain();
}

PhAudioInputLayerComponent::~PhAudioInputLayerComponent() = default;

void PhAudioInputLayerComponent::setInput(PhRef<PhMicrophoneResource> input) {
  if (_impl->input.shared() == input.shared())
    return;
  _impl->input = input.shared();
  _impl->open();
  notifyPropertyChanged("input");
}
PhRef<PhMicrophoneResource> PhAudioInputLayerComponent::getInput() const {
  return _impl->input.shared();
}

void PhAudioInputLayerComponent::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  _impl->bridge.setBus(bus);
  notifyPropertyChanged("bus");
}
const std::string &PhAudioInputLayerComponent::getBus() const {
  return _impl->bus;
}

void PhAudioInputLayerComponent::setVolume(float volume) {
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  _impl->applyGain();
  notifyPropertyChanged("volume");
}
float PhAudioInputLayerComponent::getVolume() const { return _impl->volume; }

void PhAudioInputLayerComponent::setMute(bool mute) {
  if (_impl->mute == mute)
    return;
  _impl->mute = mute;
  _impl->applyGain();
  notifyPropertyChanged("mute");
}
bool PhAudioInputLayerComponent::getMute() const { return _impl->mute; }

bool PhAudioInputLayerComponent::isOpen() const {
  return _impl->bridge.isOpen();
}

void PhAudioInputLayerComponent::onLoad() {
  _impl->loaded = true;
  _impl->open();
}

void PhAudioInputLayerComponent::onUnload() {
  _impl->loaded = false;
  _impl->close();
}

void PhAudioInputLayerComponent::onActiveInHierarchyChanged(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  // An inactive node is not heard, and does not hold the device either.
  _impl->open();
}

void PhAudioInputLayerComponent::onUpdateContent() {
  // Which channels the input is can be changed on the asset while this is
  // listening; the bridge was shaped for what it said when it opened.
  if (auto *resource = _impl->input.get())
    if (_impl->bridge.isOpen() && resource->getVersion() != _impl->opened)
      _impl->open();
}

PH_REGISTRATION {
  PhType<PhAudioInputLayerComponent>("AudioInputLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Audio Input")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .property("input", &PhAudioInputLayerComponent::getInput,
                &PhAudioInputLayerComponent::setInput)
      .meta(PhMeta::Description,
            "The input to hear: a microphone asset, which says which channels "
            "of its device it is.")
      .property("bus", &PhAudioInputLayerComponent::getBus,
                &PhAudioInputLayerComponent::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("volume", &PhAudioInputLayerComponent::getVolume,
                &PhAudioInputLayerComponent::setVolume)
      .property("mute", &PhAudioInputLayerComponent::getMute,
                &PhAudioInputLayerComponent::setMute)
      .meta(PhMeta::Description,
            "On until turned off: a microphone routed to speakers in the same "
            "room is a feedback loop.")
      .readonly_property("isOpen", &PhAudioInputLayerComponent::isOpen);
}
