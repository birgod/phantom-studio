#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>

class PhLottieResource;

/**
 * @brief Plays a Lottie animation (PhLottieResource) over its layer
 *
 * Its shapes are drawn anew at each moment, as large as the layer is on its
 * canvas: the edges stay sharp however it is scaled. The
 * PhRendererLayerComponent beside it shows the picture, with its tint and
 * blend, on a warp too.
 *
 * Played like any other content (PhTransport): by the scene, a timeline, or
 * its own buttons while the scene is stopped. Held still, whatever sets
 * `position` leads it: a fader, a sensor, a graph.
 */
class PH_API PhLottieLayerComponent : public PhLayerComponent,
                                      public PhTextureProvider2d,
                                      public PhTransportProvider {
public:
  PhLottieLayerComponent();
  ~PhLottieLayerComponent() override;

  PhLottieLayerComponent(const PhLottieLayerComponent &) = delete;
  PhLottieLayerComponent &operator=(const PhLottieLayerComponent &) = delete;

  PhRef<PhLottieResource> animation() const;
  void setAnimation(PhRef<PhLottieResource> animation);

  bool isPlaying() const;
  void setPlaying(bool playing);
  bool loop() const;
  void setLoop(bool loop);
  double playbackRate() const;
  void setPlaybackRate(double rate);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  double position() const;
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  PhTransport *transport() override;

  PhTextureResource *providedTexture() const override;
  // What makes the layer as large as the file says, and not as the picture
  // that was drawn of it.
  PhRectf wholeRect() const override;
  PhVector2f preferredLayerSize() const override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  void onActiveInHierarchyChanged(bool active) override;
  void onRewind() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
