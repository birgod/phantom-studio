#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhDrawnVolume3d.hpp"

#include <memory>
#include <string>

class PhVolumeResource;

// Shows smoke, a fire or a cloud made in another program (PhVolumeResource)
// where its node is: in metres, with the file's origin at the node. What has
// several frames is played like any other content, by the scene, a timeline or
// its own buttons; stopped, it shows the first.
//
// Nothing is worked out: no emitter, force or collider does anything to it.
class PH_API PhVolumeRendererComponent3d : public PhDrawnVolume3d,
                                           public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVolumeRendererComponent3d();
  ~PhVolumeRendererComponent3d() override;

  PhRef<PhVolumeResource> volume() const;
  void setVolume(PhRef<PhVolumeResource> volume);

  // Which channels of the file are what, by their names; empty for the ones
  // that are called so.
  const std::string &density() const;
  void setDensity(const std::string &name);
  const std::string &heat() const;
  void setHeat(const std::string &name);
  const std::string &color() const;
  void setColor(const std::string &name);
  std::string densityOptions() const;
  std::string heatOptions() const;
  std::string colorOptions() const;
  // What multiplies the warmth, for programs that have other numbers for it.
  float heatScale() const;
  void setHeatScale(float scale);
  // Cells along the longest side, at most: a finer file is made coarser.
  int maxCells() const;
  void setMaxCells(int cells);

  double playbackRate() const; // below 0 it goes backwards
  void setPlaybackRate(double rate);
  bool loop() const;
  void setLoop(bool loop);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  bool isPlaying() const;
  void setPlaying(bool playing);
  double position() const;
  double duration() const;
  void play();
  void pause();
  void stop();
  void seek(double seconds);
  PhDiagnostic status() const;

  // ── PhDrawnVolume3d ───────────────────────────────────────────────────────
  PhGpuTexture *shownSmoke() const override;
  PhVolumeDraw drawnBox() const override;
  PhMatrix4f boxMatrix() const override;
  PhVector3f boxSize() const override;

  PhTransport *transport() override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  void onActiveInHierarchyChanged(bool active) override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
