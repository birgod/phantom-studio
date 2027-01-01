#pragma once

#include "codec/volume/PhVolumeCodec.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhScene;
class PhVolumeResource;

// Which of a volume's frames is its turn: what the components that show one
// have in common (PhVolumeRendererComponent3d, PhVolumeMeshComponent3d).
class PH_API PhVolumePlayer3d : public PhTransport {
public:
  PhVolumePlayer3d();
  ~PhVolumePlayer3d() override;

  PhRef<PhVolumeResource> source;

  // Of so many; the first where there are none.
  size_t frameOf(size_t frames) const;
  void advance(double seconds);
  // Once a step: what passes of a scene that is stopped, for trying it out. One
  // that plays says itself how much time passed, and none does while it is
  // paused.
  void follow(const PhScene &scene, bool isStarted);
  // None passes until the next follow().
  void standStill() { _lastMoment.reset(); }

  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _at; }
  double duration() const override;
  void setLoop(bool loop) override { _loops = loop; }
  bool loop() const override { return _loops; }
  void setRate(double rate) override;
  double rate() const override { return _speed; }
  // It makes no sound.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

private:
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _at = 0.0;
  double _speed = 1.0;
  bool _loops = true;
  std::optional<double> _lastMoment; // PhScene::contentTime
};

// Finds its way among the channels of a file, whose names are the program's
// that wrote it.
struct PH_API PhVolumeChannels3d {
  using Channel = PhVolumeContents::Channel;
  using Channels = std::vector<Channel>;

  static const Channel *named(const Channels &channels, std::string_view name);
  // The first of the names that there is, in any case.
  static const Channel *called(const Channels &channels,
                               std::initializer_list<std::string_view> names,
                               bool isColor);
  // `name`, or without one what is called like a colour. Null for none.
  static const Channel *color(const Channels &channels,
                              const std::string &name);
  // For PhMeta::OptionsMethod: Auto, and those that are a colour or are not.
  static std::string options(const PhVolumeResource *volume, bool isColor);
};
