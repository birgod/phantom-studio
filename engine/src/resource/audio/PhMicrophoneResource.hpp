#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

class PhAudioBuffer;

/**
 * @brief An audio input: some channels of a recording device
 *
 * The input counterpart of an output route. The asset says *which channels*
 * this input is -- "the vocal microphone is input 3 of the interface" is true
 * of the show -- and its id is the input's name. Which device that interface
 * is on this machine is not here: it is kept with the machine
 * (PhAudioSettings::inputs), like an output's device, and an input this
 * machine said nothing about is the default recording device.
 *
 * The device is listened to only while the resource is enabled
 * (reference-counted by consumers, like a device), and it is shared:
 * two inputs that are two channels of one interface are one stream.
 *
 * Graph-side seam mirrors PhMediaPlayer::acquireAudioBuffer(): the graph
 * thread drains what was captured into one PhAudioBuffer block per tick. To
 * hear an input in the mix, see PhAudioInputLayerComponent.
 */
class PH_API PhMicrophoneResource : public PhDeviceResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMicrophoneResource();
  ~PhMicrophoneResource() override;

  PhMicrophoneResource(const PhMicrophoneResource &) = delete;
  PhMicrophoneResource &operator=(const PhMicrophoneResource &) = delete;
  PhMicrophoneResource(PhMicrophoneResource &&) = delete;
  PhMicrophoneResource &operator=(PhMicrophoneResource &&) = delete;

  // Which of the device's channels this input is: `channels` of them starting
  // at `channel`, counted from 0. A microphone is one channel; a stereo line
  // input is two. Channels the device does not have are silent.
  void setChannel(int channel);
  int getChannel() const;
  void setChannels(int channels);
  int getChannels() const;

  // Which device this input is on this machine (an id from
  // AudioServer.getInputDevices; empty = the default recording device). Kept
  // with the machine's settings, not in the asset: the show says which
  // channels, the computer says which interface.
  std::string getDevice() const;
  void setDevice(const std::string &device);

  // Whether the device this input is on is open and being listened to, and
  // which device that turned out to be.
  bool isCapturing() const;
  std::string deviceName() const;
  int deviceChannels() const;

  // Drain everything captured since the last call into one block (nullptr when
  // empty / no device). Called on the graph thread.
  std::shared_ptr<PhAudioBuffer> acquireAudioBuffer();

protected:
  void onEnable() override;
  void onDisable() override;
};
