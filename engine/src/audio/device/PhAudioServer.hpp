#pragma once

#include "PhApi.hpp"
#include "PhAudioBackend.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PhAudioBus;
class PhAudioChain;
class PhAudioSource;

/**
 * @brief Audio output, mixer, and device-backend registry (subsystem)
 *
 * Opens one playback device through a PhAudioBackend and mixes every registered
 * PhAudioSource in its callback. The miniaudio backend is builtin and default;
 * plugins register others (ASIO), which is the whole reason the backend is a
 * seam rather than a call.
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

  // Backend registry. Every registered backend is live at once, and a device
  // is named with its backend: "backend:local". Unlike PhMlServer there is no
  // default backend to switch between -- the laptop's own output and an
  // interface on a driver model only a plugin speaks are in use together.
  //
  // Registering the backend that the output device's id names moves the output
  // onto it; unregistering the one in use falls back to the default device.
  void registerBackend(const std::shared_ptr<PhAudioBackend> &backend);
  void unregisterBackend(const std::string &name);
  bool hasBackend(const std::string &name) const;
  PhAudioBackend *getBackend(const std::string &name) const;
  std::vector<std::string> getBackendNames() const;

  // The id of one backend's device, as getDevices() spells it. An empty
  // `local` is that backend's own default device. Here because the server is
  // the only place a device id is put together or taken apart: a backend sees
  // local ids and nothing else.
  static std::string makeDeviceId(const std::string &backend,
                                  const std::string &local = {});

  // Open the device `desc.deviceId` names. The one entry point to the device
  // layer, for capture as much as for playback (PhMicrophoneResource).
  //
  // An empty id is the system default: the first backend, in registration
  // order, that has one. So is any id that cannot be opened -- not attached,
  // refused, or belonging to a backend that is not loaded -- with a warning
  // that says which. Null only when no backend could open anything.
  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) const;

  // Register / unregister a persistent source for mixing. Thread-safe. The
  // caller retains ownership and must removeSource() before destroying it.
  // An empty bus name means the master mix; a source is on exactly one bus,
  // because reading a pull-based source twice consumes it twice.
  void addSource(PhAudioSource *source);
  void addSource(PhAudioSource *source, const std::string &busName);
  void removeSource(PhAudioSource *source);

  // Fire-and-forget playback: the server owns the voice and drops it once it
  // reports isFinished(). Used for short clips (PhAudioClipResource).
  void playOneShot(std::shared_ptr<PhAudioSource> voice);
  void playOneShot(std::shared_ptr<PhAudioSource> voice,
                   const std::string &busName);

  // Buses. The master bus always exists and is what reaches the speakers;
  // bus(name) creates one on demand. A bus exists so that what leaves the
  // machine and what the operator hears can differ, and so an output can be
  // handed a specific mix.
  PhAudioBus *masterBus() const;
  PhAudioBus *bus(const std::string &name);
  PhAudioBus *getBus(const std::string &name) const;
  std::vector<std::string> getBusNames() const;
  // The master bus cannot be removed; another bus's sources return to it.
  void removeBus(const std::string &name);
  // Republish the mix after editing a bus in place (gain, chain, taps).
  void busChanged();

  // Render one block of the whole mix into `output` (interleaved, `channels`),
  // returning the frames produced. Adds to what is there.
  //
  // The mixer is not the device's: an output with its own hardware clock (SDI)
  // asks for audio on that clock, and a headless render has no callback at all.
  // The open device is one caller of this. Realtime-safe, and must be driven by
  // one thread at a time.
  int renderMix(float *output, int frames, int channels);

  // Master processor chain, run over the master bus on its way out. Built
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

  // Which device to open, as an id from getDevices(). Empty means the system
  // default. Reopens the output device.
  void setOutputDeviceId(const std::string &deviceId);
  const std::string &getOutputDeviceId() const;

  // What every backend can open right now. The ids are what
  // setOutputDeviceId() and PhAudioDeviceDesc::deviceId take, and they survive
  // a restart, so they are also what a settings file keeps.
  std::vector<PhAudioDeviceInfo> getDevices(PhAudioDirection direction) const;
  std::vector<PhAudioDeviceInfo> getOutputDevices() const;
  std::vector<PhAudioDeviceInfo> getInputDevices() const;

  // Which device the mix is going to, or empty in silent mode. Reads the open
  // device, not the request: the two differ when the named one is unplugged.
  std::string getOutputDeviceName() const;

  int sampleRate() const { return format().sampleRate; }
  int channels() const { return format().channels; }
};
