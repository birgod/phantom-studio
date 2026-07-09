#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>

class PhAudioBuffer;
struct SDL_AudioStream;

/**
 * @brief Live microphone / audio input device (SDL3 recording)
 *
 * The input counterpart of PhAudioServer's output device: opens an SDL
 * recording stream at the shared mixing format and captures interleaved float
 * PCM into a ring tap. The device runs only while the resource is enabled
 * (reference-counted by consumers, like PhWebCamTextureResource), so it is
 * idle until a graph taps it. Headless / no device => null mode (no capture).
 *
 * Graph-side seam mirrors PhMediaPlayerResource::acquireAudioBuffer(): the
 * graph thread drains captured samples into one PhAudioBuffer block per tick.
 */
class PH_API PhMicrophoneResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  static void captureCallback(void *userdata, SDL_AudioStream *stream,
                              int additionalAmount, int totalAmount);

public:
  PhMicrophoneResource();
  ~PhMicrophoneResource() override;

  PhMicrophoneResource(const PhMicrophoneResource &) = delete;
  PhMicrophoneResource &operator=(const PhMicrophoneResource &) = delete;
  PhMicrophoneResource(PhMicrophoneResource &&) = delete;
  PhMicrophoneResource &operator=(PhMicrophoneResource &&) = delete;

  bool isCapturing() const;

  // Drain everything captured since the last call into one block (nullptr when
  // empty / no device). Called on the graph thread.
  std::shared_ptr<PhAudioBuffer> acquireAudioBuffer();

protected:
  void onEnable() override;
  void onDisable() override;
};
