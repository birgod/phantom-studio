#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhAudioBackend.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PhAudioChain;
class PhAudioSource;

/**
 * @brief Audio output, mixer, and device-backend registry (subsystem)
 *
 * Opens one playback device through a PhAudioBackend and mixes every registered
 * PhAudioSource in its callback. The SDL3 backend is builtin and default;
 * plugins register others (ASIO / JACK / low latency), which is the whole
 * reason the backend is a seam rather than a call.
 *
 * When no device can be opened (headless / CI) the server runs in null mode:
 * sources may still register, but nothing is pulled and no audio is produced.
 * This keeps the engine headless-capable -- playback clocks fall back to wall
 * time upstream.
 */
class PH_API PhAudioServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioServer();
  ~PhAudioServer() override;

  PhAudioServer(const PhAudioServer &) = delete;
  PhAudioServer &operator=(const PhAudioServer &) = delete;
  PhAudioServer(PhAudioServer &&) = delete;
  PhAudioServer &operator=(PhAudioServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Backend registry. Mirrors PhMlServer / PhAiServer: the first registered
  // backend is the default, and setDefaultBackend() overrides it.
  void registerBackend(const std::shared_ptr<PhAudioBackend> &backend);
  void unregisterBackend(const std::string &name);
  bool hasBackend(const std::string &name) const;
  PhAudioBackend *getBackend(const std::string &name) const;
  std::vector<std::string> getBackendNames() const;

  // Reopens the output device on the new backend. Registered sources survive.
  void setDefaultBackend(const std::string &name);
  PhAudioBackend *getDefaultBackend() const;

  // Open a device on the default backend. The one entry point to the device
  // layer, so capture-side callers (PhMicrophoneResource) name no backend
  // either. Null when nothing could be opened.
  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) const;

  // Register / unregister a persistent source for mixing. Thread-safe. The
  // caller retains ownership and must removeSource() before destroying it.
  void addSource(PhAudioSource *source);
  void removeSource(PhAudioSource *source);

  // Fire-and-forget playback: the server owns the voice and drops it once it
  // reports isFinished(). Used for short clips (PhAudioClipResource).
  void playOneShot(std::shared_ptr<PhAudioSource> voice);

  // Master processor chain, run over the mix on its way to the device. Built
  // whole on the calling thread and handed over -- the running one is never
  // edited, which is what lets the audio thread take it without waiting.
  // Passing nullptr installs an empty chain, which is a pass-through.
  void setChain(std::unique_ptr<PhAudioChain> chain);
  bool hasChain() const;

  bool isDeviceOpen() const;

  // The open output device, or null in silent mode. Read-only access for
  // whoever needs to ask what is actually running -- a settings panel, or a
  // null device a caller drives by hand.
  PhAudioDevice *getOutputDevice() const;

  // What the mixer runs at. Sources produce samples at these values; it is
  // whatever the open device settled on, not a constant, so nothing downstream
  // may bake in a channel count.
  const PhAudioFormat &format() const;

  // Ask for a different one. Reopens the output device, which may settle on
  // something else, so read format() back rather than assuming this took.
  void setFormat(const PhAudioFormat &format);

  // Which device to open, as a backend-local id from enumerateDevices().
  // Empty means the system default. Reopens the output device.
  void setOutputDeviceId(const std::string &deviceId);
  const std::string &getOutputDeviceId() const;

  int sampleRate() const { return format().sampleRate; }
  int channels() const { return format().channels; }
};
