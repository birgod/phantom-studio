#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhLiquidSurface.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "render/PhParticleShadows.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhParticleHost.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class PhNode3d;
class PhPbrMaterial3dResource;
class PhSurfaceMaterial3dResource;

// Particles in a 3D scene (PhParticleHost). Born on the asset's shape, or on
// what another node shows: its mesh, bent as it is drawn, its point cloud, or
// the points its sensor measures now. A source texture stands upright on the
// node, a unit high. Those of an asset with a mesh are copies of it, drawn as
// any other surface; so is the one surface round a liquid
// (PhParticleSettings::liquidSurface).
class PH_API PhParticleComponent3d
    : public PhParticleHost<PhComponent3d, PhNode3d>,
      public PhCachedSimulation3d {
public:
  PhParticleComponent3d();
  ~PhParticleComponent3d() override;

  // They cast shadows: copies of a mesh and a liquid's surface as things do,
  // which hides from projectors what is behind them; pictures and bands that
  // cover what is behind them as smoke does (shadowCaster).
  bool castShadows() const { return _castShadows; }
  void setCastShadows(bool cast);

  // Off, they are there only for what goes by them: copies on them, smoke from
  // them, what is born of them.
  bool drawn() const { return _drawn; }
  void setDrawn(bool drawn);

  // Which layers' colliders they run into, with an asset that collides.
  uint32_t collisionMask() const { return _collisionMask; }
  void setCollisionMask(uint32_t mask);

  // Where the source's node is a water surface, they are born of its splashes.
  // Where the source's node sends out particles itself, they are born of those,
  // and this is when. Their time is then that of those.
  PhParticleEvent sourceEvent() const { return _sourceEvent; }
  void setSourceEvent(PhParticleEvent event);
  float inheritVelocity() const { return _inheritVelocity; }
  void setInheritVelocity(float part);
  // Of a Splash, how fast the liquid is whipped up where the first come, in
  // metres a second.
  float splashSpeed() const { return _splashSpeed; }
  void setSplashSpeed(float speed);

  // From the space they move in to the world.
  PhMatrix4f modelMatrix() const;
  // For copies of meshes to stand on them (PhParticleSystem::placements), as
  // they were last brought up to the moment. Null while they are not shown.
  const PhParticleSystem *placed();

  // What they are shown as where that is made of a material: copies of a mesh,
  // in the world, or one surface round them all; neither for pictures and
  // bands. Good until the next moment.
  struct Made {
    std::shared_ptr<PhSurfaceMaterial3dResource> material;
    std::shared_ptr<PhMesh3dResource> mesh;
    PhMeshPlacements placements;
    const PhLiquidSurface *liquid = nullptr;
    PhMatrix4f toWorld = PhMatrix4f::Identity(); // of that surface
  };
  Made madeOf();

  // ── PhCachedSimulation3d ──────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Particles"; }
  uint32_t recordStride() const override;
  bool isRecordedFromGpu() const override { return true; }
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  void setReplayed(bool replayed) override { setReplayedParticles(replayed); }
  bool showRecord(const Replay &replay) override;

  bool hasLiveContent() const override;
  bool drawsInPass(PhRender3dPass pass) const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  void prepareView3d(const PhRender3dContext &context) override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  bool scattersLight() const override;
  void render3d(const PhRender3dContext &context) override;
  uint64_t depthSignature() const override;
  // What of them is in the way of the scene's lights as smoke is, if any. Good
  // for as long as this is, until the next moment.
  std::optional<PhParticleCaster> shadowCaster();
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                    double previousTime) override;
  void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                      const PhMotionView &view) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  // The mesh they are copies of, if any, and what it is made of.
  std::shared_ptr<PhMesh3dResource> mesh() const;
  std::shared_ptr<PhSurfaceMaterial3dResource> material() const;
  // They are shown as one surface round them all.
  bool hasSurface() const;
  // Or as copies: made of the material, either way.
  bool isMade() const { return hasSurface() || mesh() != nullptr; }
  // Whichever of the two, once the particles are prepared.
  void makeShown();
  // Trails, or lines between them.
  bool hasBands() const;
  // How many metres one of the space they move in is, and how many across one
  // of size 1.
  float unit() const;
  float sizeOfOne() const;
  std::vector<PhParticleSystem::Collider> colliders() const;
  std::vector<PhParticleSystem::Force> forces() const;
  // What they run into and what moves them, for the step.
  void gatherSurroundings();
  // Whose particles these are born of, if any.
  PhParticleComponent3d *leader() const;
  // The first of those before it, each born of the next; null when there is
  // none that is shown, or they go round in a circle.
  PhParticleComponent3d *firstLeader();
  bool isShown() const;
  // Those shown that are born of these.
  std::vector<PhParticleComponent3d *> followers() const;
  PhParticlePlayback::Follow follow(const PhMatrix4f &leaderModel);
  void followed();
  void drawMeshes(const PhRender3dContext &context);
  void drawSurface(const PhRender3dContext &context);
  PhParticleSystem::View viewOf(const PhRender3dContext &context) const;

  PhMeshSurfaceTable _surface;
  PhPlacementTrack _motion; // of those that are copies of a mesh
  PhLiquidSurface _liquid;
  uint64_t _liquidOf = 0;      // what it was made of
  uint64_t _liquidVersion = 0; // another whenever it is
  std::shared_ptr<PhPbrMaterial3dResource> _plain;
  bool _castShadows = true;
  bool _drawn = true;
  uint32_t _collisionMask = 0xffffffffu;
  PhParticleEvent _sourceEvent = PhParticleEvent::Alive;
  float _inheritVelocity = 0.0f;
  float _splashSpeed = 0.5f;
};
