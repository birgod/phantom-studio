#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <memory>

class PhAudioSource;
struct SDL_AudioStream;

/**
 * @brief SDL3-based audio output and mixer (subsystem)
 *
 * Opens a single playback device at a fixed float format and mixes every
 * registered PhAudioSource in the device callback. When no device can be
 * opened (headless / CI) the server runs in null mode: sources may still
 * register, but nothing is pulled and no audio is produced. This keeps the
 * engine headless-capable — playback clocks fall back to wall time upstream.
 */
class PH_API PhAudioServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  static void audioCallback(void *userdata, SDL_AudioStream *stream,
                            int additionalAmount, int totalAmount);

public:
  // Fixed mixing format. Sources produce samples at these values.
  static constexpr int kSampleRate = 48000;
  static constexpr int kChannels = 2;

  PhAudioServer();
  ~PhAudioServer() override;

  PhAudioServer(const PhAudioServer &) = delete;
  PhAudioServer &operator=(const PhAudioServer &) = delete;
  PhAudioServer(PhAudioServer &&) = delete;
  PhAudioServer &operator=(PhAudioServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Register / unregister a persistent source for mixing. Thread-safe. The
  // caller retains ownership and must removeSource() before destroying it.
  void addSource(PhAudioSource *source);
  void removeSource(PhAudioSource *source);

  // Fire-and-forget playback: the server owns the voice and drops it once it
  // reports isFinished(). Used for short clips (PhAudioClipResource).
  void playOneShot(std::shared_ptr<PhAudioSource> voice);

  bool isDeviceOpen() const;
  int sampleRate() const { return kSampleRate; }
  int channels() const { return kChannels; }
};
