#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhCroppableLayer.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

class PhResource;
class PhTextureResource;
class PhTransport;

/**
 * @brief Scene media player: shows a media input's frames as a 2D source
 *
 * Places any media input — a movie, a stream, a card — or the picture of a
 * device — a webcam, a depth camera — in a 2D scene and exposes its current
 * frame. A pure content source (PhImageSource2d): it
 * uploads that frame to a texture but does not draw — add a renderer
 * (PhImageRenderer2d / warp / mask) on the same node to show it.
 *
 * Transport reaches a movie and is inert on a live input, which is the same
 * thing PhTransportProvider says by returning null there: a camera has no
 * position for a timeline to conduct.
 */
class PH_API PhMediaPlayerLayerComponent : public PhLayerComponent,
                                           public PhTextureProvider2d,
                                           public PhCroppableLayer,
                                           public PhTransportProvider,
                                           public PhPaced {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void onPaceChanged(const PhPlayPace &pace, const char *property) override;
  const PhTransport *pacedPlayer() const override;

public:
  PhMediaPlayerLayerComponent();
  ~PhMediaPlayerLayerComponent() override;

  PhMediaPlayerLayerComponent(const PhMediaPlayerLayerComponent &) = delete;
  PhMediaPlayerLayerComponent &
  operator=(const PhMediaPlayerLayerComponent &) = delete;

  // A media asset or a device (PhMediaPlayback::setSource).
  void setSource(PhRef<PhResource> source);
  PhRef<PhResource> source() const;
  // Which of the device's sensors, when the source is a device.
  void setSensor(const std::string &name);
  const std::string &sensor() const;
  std::string sourceOptions() const;
  std::string sensorOptions() const;
  bool hasDeviceSource() const;

  void setLoop(bool loop);
  bool loop() const;
  void setVolume(float volume);
  float volume() const;
  // Which mix the movie's sound is heard on (PhAudioMixSettings). Empty =
  // master.
  void setAudioBus(const std::string &bus);
  const std::string &audioBus() const;
  void setMute(bool mute);
  bool mute() const;
  void setPlaying(bool playing);
  bool isPlaying() const;
  void setPlayOnStart(bool playOnStart);
  bool playOnStart() const;
  void setFlipHorizontal(bool flip);
  void setFlipVertical(bool flip);
  // What is trimmed off each edge of the frame, and its flat rows; see
  // PhSpriteLayerComponent.
  PhTextureCrop2d crop() const override;
  void setCrop(const PhTextureCrop2d &crop) override;
  float cropLeft() const;
  void setCropLeft(float crop);
  float cropTop() const;
  void setCropTop(float crop);
  float cropRight() const;
  void setCropRight(float crop);
  float cropBottom() const;
  void setCropBottom(float crop);
  double duration() const;

  // Whether the current source has a playhead, which is what makes loop,
  // volume, playing and duration mean anything here. Asked of the asset rather
  // than of transport(): those rows have to be decidable on a stopped scene,
  // where nothing is open yet. Named on the reflection surface so the property
  // panel -- and a script -- can ask the same question.
  bool hasPositionedSource() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  // PhTextureProvider2d: the live texture holding the player's current frame.
  PhTextureResource *providedTexture() const override;
  bool flipHorizontal() const override;
  bool flipVertical() const override;
  PhRectf sourceRect() const override;

  // PhTransportProvider: the open source's playhead, so a timeline can conduct
  // it. Null for a live input, which the timeline reads as nothing to conduct.
  PhTransport *transport() override;

  // A live input must keep a stopped scene updating before its first frame has
  // reached the texture. Waiting for providedTexture()->isLive() creates a
  // deadlock: the texture only becomes live after onUpdateContent() pushes that
  // frame.
  bool hasLiveContent() const override;

  void onUpdateContent() override;
  void onActiveInHierarchyChanged(bool active) override;
  void onRewind() override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
