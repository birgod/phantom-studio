#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <string>

class PhMicrophoneResource;

/**
 * @brief A live audio input heard in the mix
 *
 * Puts an input -- a microphone asset, which is some channels of a recording
 * device -- on a bus, the way PhAudioPlayerLayerComponent puts a clip on one.
 * What comes in at the device is heard on that bus a few hundredths of a
 * second later: the input's device and the output's run on different clocks,
 * and something has to sit between them (PhAudioInputBridge).
 *
 * **Muted until someone says otherwise.** A microphone and a pair of speakers
 * in the same room are a feedback loop the moment one is routed to the other,
 * and adding a component is not a decision to do that.
 */
class PH_API PhAudioInputLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioInputLayerComponent();
  ~PhAudioInputLayerComponent() override;

  PhAudioInputLayerComponent(const PhAudioInputLayerComponent &) = delete;
  PhAudioInputLayerComponent &
  operator=(const PhAudioInputLayerComponent &) = delete;

  void setInput(PhRef<PhMicrophoneResource> input);
  PhRef<PhMicrophoneResource> getInput() const;

  // Which mix the input is heard on (PhAudioMixSettings). Empty = master.
  void setBus(const std::string &bus);
  const std::string &getBus() const;
  void setVolume(float volume);
  float getVolume() const;
  void setMute(bool mute);
  bool getMute() const;

  // Whether the input is in the mix right now: it has an input and the node
  // is active.
  bool isOpen() const;

  void onActiveInHierarchyChanged(bool active) override;

  void onLoad() override;
  void onUnload() override;
  // The input asset may be re-patched while this is listening to it.
  void onUpdateContent() override;
};
