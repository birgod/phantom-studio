#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhParticleResource;
class PhParticleSystem;

// What a particle is left to do once it is born.
enum class PhParticleSpace {
  World, // it goes its own way: a moving emitter leaves a trail
  Local, // it moves, turns and grows with the node
};

// Sends out the particles of an asset from where its node is. Played like any
// other content (PhTransport): by the scene, a timeline, or its own buttons
// while the scene is stopped.
class PH_API PhParticleComponent3d : public PhComponent3d,
                                     public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhParticleComponent3d();
  ~PhParticleComponent3d() override;

  PhParticleComponent3d(const PhParticleComponent3d &) = delete;
  PhParticleComponent3d &operator=(const PhParticleComponent3d &) = delete;

  PhRef<PhParticleResource> particles() const;
  void setParticles(PhRef<PhParticleResource> particles);
  PhParticleSpace space() const;
  void setSpace(PhParticleSpace space);

  // Factors on what the asset says, for this emitter: the knobs a graph, a
  // timeline or a sensor turns.
  float rateScale() const;
  void setRateScale(float scale);
  float speedScale() const;
  void setSpeedScale(float scale);
  float sizeScale() const;
  void setSizeScale(float scale);
  PhColor tint() const;
  void setTint(const PhColor &tint);

  // Two emitters of one seed and one asset send out the same particles.
  int seed() const;
  void setSeed(int seed);

  double emitDuration() const;
  void setEmitDuration(double seconds);
  bool loop() const;
  void setLoop(bool loop);
  double playbackRate() const;
  void setPlaybackRate(double rate);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  bool isPlaying() const;
  void setPlaying(bool playing);
  void play();
  void pause();
  void stop();
  void seek(double seconds);
  double position() const;

  PhDiagnostic status() const;
  // PhParticleSystem::liveCount.
  int liveCount() const;
  const PhParticleSystem &system() const;

  PhTransport *transport() override;

  bool drawsInPass(PhRender3dPass pass) const override;
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
