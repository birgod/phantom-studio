#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhWaterMaterial3d.hpp"
#include "render/PhWaterMesh.hpp"
#include "render/PhWaterPlayback.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

class PhGpuBuffer;

// Water that lies over its node's x and z: a still pool, a lake with the wind
// on it, or a sea. What goes into it, the scene's colliders, the points or
// particles of a node, a finger, sets off ripples, which go on over the
// wind's waves.
//
// It is the surface alone, with nothing to it below: seen through it is dimmed
// by how far off what is behind lies. It has its own look, or any material of a
// mesh; its texture coordinates are metres.
class PH_API PhWaterSurfaceComponent3d : public PhComponent3d,
                                         public PhTransportProvider {
public:
  using Waves = PhWaterWaves::Settings;
  using Ripples = PhWaterRipples::Settings;
  using Look = PhWaterMaterial3d::Look;

  PhWaterSurfaceComponent3d();
  ~PhWaterSurfaceComponent3d() override;

  // Its sides along x and z are the ripples'.
  const Ripples &ripples() const { return _ripples; }
  template <typename V>
  void change(V Ripples::*member, V value, const char *property) {
    set(_ripples.*member, value, property);
  }
  const Waves &waves() const { return _waves; }
  template <typename V>
  void change(V Waves::*member, V value, const char *property) {
    set(_waves.*member, value, property);
    _playback.setWaves(_waves); // what floats asks for them before a picture
  }
  // The colours in it are as authored, for a display.
  const Look &look() const { return _look; }
  template <typename V>
  void change(V Look::*member, V value, const char *property) {
    set(_look.*member, value, property);
  }
  // Drawn with this instead of its own look; null for that.
  PhRef<PhSurfaceMaterial3dResource> material() const;
  void setMaterial(PhRef<PhSurfaceMaterial3dResource> material);
  // Of its mesh, along each side.
  int detail() const { return _detail; }
  void setDetail(int cells);

  // How many times its weight what is all under is lifted by: at 2 a thing
  // floats half out of it, at 0 nothing does. And how fast it takes along what
  // moves in it, a second.
  float buoyancy() const { return _buoyancy; }
  void setBuoyancy(float times);
  float drag() const { return _drag; }
  void setDrag(float drag);
  // Whether anything is lifted by it now.
  bool floats() const;
  // Which layers' colliders stir it and float in it, a bit each.
  uint32_t collisionMask() const { return _collisionMask; }
  void setCollisionMask(uint32_t mask);
  // A node whose points or particles do, each a ball so large.
  PhRef<PhNode3d> source() const { return _source; }
  void setSource(PhRef<PhNode3d> source);
  float sourceRadius() const { return _sourceRadius; }
  void setSourceRadius(float metres);
  // A pointer on it does.
  bool touchable() const { return _touchable; }
  void setTouchable(bool touchable);
  float touchRadius() const { return _touchRadius; }
  void setTouchRadius(float metres);

  // Something `radius` large falls in at a place of the world, and leaves a
  // hollow so deep for a moment. Nothing while it is stopped.
  void splash(const PhVector3f &position, float radius, float depth);
  // How high the wind's waves stand at a place of the world, over where the
  // water lies when still, in metres; the ripples are not in it.
  float heightAt(const PhVector3f &position) const;

  double playbackRate() const { return _playback.rate(); }
  void setPlaybackRate(double rate);
  bool playOnStart() const { return _playOnStart; }
  void setPlayOnStart(bool playOnStart);
  bool isPlaying() const {
    return _playback.playbackState() == PhPlaybackState::Playing;
  }
  void setPlaying(bool playing);
  void play();
  void pause();
  void stop();
  void seek(double seconds);
  double position() const { return _playback.position(); }
  PhDiagnostic status() const { return _status.get(); }
  const PhWaterPlayback &playback() const { return _playback; }
  const PhWaterMesh &mesh() const { return _mesh; }
  // Where it splashes, for particles to be born of: to be asked for anew for
  // each picture, and there from the second on.
  PhParticleSystem::Source::Water splashes();

  PhTransport *transport() override { return &_playback; }

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  bool drawsInPass(PhRender3dPass pass) const override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  int transparentOrder() const override;
  void prepareView3d(const PhRender3dContext &context) override;
  void render3d(const PhRender3dContext &context) override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  PhAABB drawnBounds() const override;
  std::optional<PhAABB> extent() const override { return drawnBounds(); }
  PhTouch3d touch(const PhPictureRay3d &ray) const override;
  void onPointerDown(const PhPointerEvent3d &event) override;
  void onPointerMove(const PhPointerEvent3d &event) override;
  void onPointerUp(const PhPointerEvent3d &event) override;
  void onActiveInHierarchyChanged(bool active) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  // A node leaves and enters scenes unloaded.
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  template <typename V>
  void set(V &held, const V &value, const char *property) {
    if (held == value)
      return;
    held = value;
    notifyPropertyChanged(property);
  }
  PhWaterRipples::Points pointsOfSource();
  PhSurfaceMaterial3dResource &drawnWith();
  // Along a line of the world to where the still water is; below 0 for a miss.
  float meets(const PhVector3f &from, const PhVector3f &along) const;
  // A place of the world in the water's own space; nothing where it is
  // squashed flat.
  std::optional<PhVector3f> inWater(const PhVector3f &position) const;
  PhDiagnostic diagnostic(bool isSourceThere) const;

  Waves _waves;
  Ripples _ripples;
  Look _look;
  PhRef<PhSurfaceMaterial3dResource> _material;
  int _detail = 512;
  float _buoyancy = 2.0f;
  float _drag = 3.0f;
  uint32_t _collisionMask = 0xffffffffu;
  PhRef<PhNode3d> _source;
  float _sourceRadius = 0.05f;
  bool _touchable = true;
  float _touchRadius = 0.12f;
  bool _playOnStart = true;

  PhWaterPlayback _playback;
  PhWaterMesh _mesh;
  PhWaterMaterial3d _own;
  std::shared_ptr<PhGpuBuffer> _points; // held until they have been looked at
  // Where each pointer that is down last stirred it.
  std::map<int, PhVector3f> _touches;
  std::optional<double> _lastMoment;
  PhStatus _status;
};
