#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhResource;
class PhTransport;

/**
 * @brief Scene media player: draws a media input's frames on a world quad
 *
 * The 3D counterpart of PhMediaPlayerLayerComponent. Places any media input — a
 * movie, a camera, a stream, a card — in a 3D scene and draws its current frame
 * as an unlit quad. A movie gets a playhead of its own per component, so two
 * components play one file independently; a live input is shared, because there
 * is only one "now" to show.
 *
 * Transport reaches a movie and is inert on a live input, which is the same
 * thing PhTransportProvider says by returning null there.
 */
class PH_API PhMediaPlayerComponent3d : public PhComponent3d,
                                        public PhTransportProvider,
                                        public PhPaced {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void onPaceChanged(const PhPlayPace &pace, const char *property) override;
  const PhTransport *pacedPlayer() const override;

public:
  PhMediaPlayerComponent3d();
  ~PhMediaPlayerComponent3d() override;

  PhMediaPlayerComponent3d(const PhMediaPlayerComponent3d &) = delete;
  PhMediaPlayerComponent3d &
  operator=(const PhMediaPlayerComponent3d &) = delete;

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

  // PhTransportProvider: the open source's playhead, so a timeline can conduct
  // it. Null for a live input, which the timeline reads as nothing to conduct.
  PhTransport *transport() override;

  // Drawable: presents the source's current frame and draws it as a world-space
  // quad (unlit), so a placed media player shows its picture in a 3D scene.
  void render3d(const PhRender3dContext &context) override;

  // Where a ray meets the picture; a miss while there is none. touch() is one
  // always: a picture is no thing to take hold of, and lets pointers through
  // to what is behind it, unless something beside it wants them.
  PhTouch3d touchPicture(const PhPictureRay3d &ray) const;

  // Streams on its own, so a stopped scene must keep redrawing.
  bool hasLiveContent() const override;

  // Takes the frame for this step. The other half of hasLiveContent.
  void onUpdateContent() override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

private:
  bool ensureGpu();
};
