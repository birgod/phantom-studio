#pragma once

#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>
#include <string>

class PhVolumeResource;

// Makes a mesh of a shape from a .vdb (PhVolumeResource) -- a liquid, a rock, a
// creature -- or of where its smoke has a certain thickness, and shows that on
// its node: in metres, with the file's origin at the node. Like any mesh it has
// materials and shadows, things collide with it, and the components after it
// change it.
//
// What has several frames is played like any other content, by the scene, a
// timeline or its own buttons; stopped, it shows the first. Each frame is a
// mesh of its own, made on threads ahead of its time.
class PH_API PhVolumeMeshComponent3d : public PhMeshModifierComponent3d,
                                       public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVolumeMeshComponent3d();
  ~PhVolumeMeshComponent3d() override;

  PhRef<PhVolumeResource> volume() const;
  void setVolume(PhRef<PhVolumeResource> volume);
  // Which channel of the file it is the surface of, by its name; empty for the
  // first shape, or the smoke where there is none.
  const std::string &shape() const;
  void setShape(const std::string &name);
  std::string shapeOptions() const;
  // That one says how far it is to the surface, or how much there is.
  bool isOfShape() const;
  bool isOfSmoke() const;
  // Metres further out than a shape is; below 0 further in.
  float offset() const;
  void setOffset(float metres);
  // How much smoke there is where the surface goes.
  float threshold() const;
  void setThreshold(float amount);
  // Empty for the channel that is called like one.
  const std::string &color() const;
  void setColor(const std::string &name);
  std::string colorOptions() const;
  // Cells along the longest side, at most: a finer file is made coarser.
  int maxCells() const;
  void setMaxCells(int cells);
  float simplify() const;
  void setSimplify(float amount);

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

  PhTransport *transport() override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onActiveInHierarchyChanged(bool active) override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onUnload() override;
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool waitForFirst() override;
  bool needsMesh() const override { return false; }
};
