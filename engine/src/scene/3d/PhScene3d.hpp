#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhEditorOverlayRenderer.hpp"
#include "scene/PhScene.hpp"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

class PhSensorSourceResource;

class PhResource;
struct PhVideoFrame;
class PhAudioListenerComponent3d;
class PhNode3d;
class PhPhysicsWorldComponent3d;
class PhCameraComponent3d;
class PhLightComponent3d;
class PhStereoPicture;
class PhUvCameraComponent3d;
class PhUvPicture;
class PhViewPasses;
class PhPanoramaRenderer;
class PhSceneShots3d;
class PhShotRenderer;
struct PhShotQuality;
class PhPanoramicCameraComponent3d;
class PhRenderTextureResource;
class PhPostProcessChain;
class PhGpuTexture;
class PhMeshBends3d;
class PhMeshRenderBatch3d;

enum class PhScene3dRenderMode {
  Runtime,
  Editor,
};

// What a view of a scene is drawn into: linear HDR
// (PhPostProcessChain::HdrFormat) and a D32F depth that can be sampled.
struct PhScene3dTarget {
  PhGpuTexture *color = nullptr;
  PhGpuTexture *depth = nullptr;
  // With several samples: drawn into in place of the two, and its colour
  // resolved into `color`.
  PhGpuTexture *msaaColor = nullptr;
  PhGpuTexture *msaaDepth = nullptr;
  PhColor clearColor;
  // Something after the passes reads `depth`. Never there with several samples.
  bool keepsDepth = false;
  // One of several views side by side in the target; the first clears it.
  std::optional<PhGpuScissor> tile;
  bool clear = true;
  // PhMovingDetail::Detail, of which it has the pixels already.
  float coarseness = 1.0f;
  float resolution = 1.0f;
};

class PH_API PhScene3d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3d();
  ~PhScene3d() override;

  PhScene3d(const PhScene3d &) = delete;
  PhScene3d &operator=(const PhScene3d &) = delete;
  PhScene3d(PhScene3d &&) = delete;
  PhScene3d &operator=(PhScene3d &&) = delete;

  void setRuntimeCamera(PhCameraComponent3d *camera);
  PhCameraComponent3d *runtimeCamera();
  const PhCameraComponent3d *runtimeCamera() const;

  // Enabled lights in the node tree, in document order.
  std::vector<PhLightComponent3d *> lights() const;

  void setClearColor(const PhColor &color);
  PhColor clearColor() const;

  void setAmbientLight(const PhColor &color);
  PhColor ambientLight() const;

  // Another number once something that is shown has moved.
  uint64_t moves() const;

  // Simulation worlds present in the scene, in document order. Empty means the
  // scene does not simulate. The first is the scene default: it owns every body
  // that has no world among its ancestors.
  std::vector<PhPhysicsWorldComponent3d *> physicsWorlds() const;

  // Where the ears are, or null. First in document order wins, the same rule
  // the environment follows and for the same reason. Every sound that plays
  // asks for it in every step.
  PhAudioListenerComponent3d *audioListener() const;

  // What the skins and blend shapes of a step still are to have the GPU do.
  PhMeshBends3d &meshBends() const;

  PhNode3d *rootNode();
  const PhNode3d *rootNode() const;
  PhSceneNode *rootSceneNode() const override;
  void placeNewNode(PhSceneNode &parent, PhSceneNode &node) const override;
  size_t newNodeIndex() const override { return 0; }
  PhNode3d *createNode(const std::string &name = "Node");
  PhNode3d *createNodeWithComponent(const std::string &componentTypeName,
                                    const std::string &name = "");
  PhNode3d *createNodeWithComponentProperties(
      const std::string &componentTypeName,
      const std::map<std::string, PhVariant> &properties,
      const std::string &name = "");
  std::vector<std::string> componentTypeNames() const;
  std::vector<PhVariant> componentTypeCatalog() const;
  std::map<std::string, PhVariant>
  describeComponentType(const std::string &typeName) const;

  // World-space bounds of everything the scene draws. Empty when it draws
  // nothing. Used to fit a directional light's shadow projection, which has no
  // position of its own to derive one from.
  PhAABB computeWorldBounds() const;

  // Everything the frame's lighting needs before anything is shaded: a depth
  // map for each source that has to know what it can see from where it stands
  // (a shadow-casting light, any projector), and the current frame of each
  // image a source projects. Opens its own render passes, so it must run before
  // the scene pass.
  //
  // Cheap to call repeatedly. The maps depend on the geometry and on the
  // viewpoints, not on the camera looking at them, so the several views of one
  // frame -- and consecutive frames in which nothing moved -- reuse the atlas
  // instead of rebuilding it.
  void prepareLightMaps(PhGpuCommandBuffer &commandBuffer,
                        PhScene3dRenderMode mode);

  // Resolve the scene's environment and re-convolve its prefiltered lighting if
  // the source changed. Opens its own render passes, so it must run before the
  // scene pass is begun; renderScene then uses what it found. What the scene
  // does to its finished picture (PhPostEffect3d) is collected here as well.
  void prepareEnvironment(PhGpuCommandBuffer &commandBuffer,
                          PhScene3dRenderMode mode);

  // The environment prepareEnvironment resolved, or null when the scene has
  // none. Valid until the next call.
  const PhEnvironmentRenderData *frameEnvironment() const;

  // Set a view's chain up as this scene has its picture finished: exposure,
  // tone curve and post effects are the scene's and not the viewer's, so every
  // view of it -- a viewport, a camera's texture, a panorama -- goes through
  // here. Without an environment the chain keeps the curve it was given.
  // `panorama` is the camera when the picture is one: it may go all the way
  // round, and has no lens in front of it.
  // Some of its light sources are pictures that are put on things.
  bool hasDecals(PhScene3dRenderMode mode) const;
  void gradeView(PhPostProcessChain &chain,
                 const PhPanoramicCameraComponent3d *panorama = nullptr) const;
  // What the last scene pass's drawn things asked of the passes after it.
  // Valid until the next pass.
  const PhRender3dRequests &frameRequests() const;

  // Lit geometry, opaque then transparent, into `target`. Opens its own
  // passes; false when the GPU would not. One that `standsAlone` is not one of
  // many through `camera`: what is made up over several pictures is there at
  // once, and how things move is not.
  bool renderScene(PhGpuCommandBuffer &commandBuffer,
                   PhCameraComponent3d &camera, PhScene3dRenderMode mode,
                   const PhScene3dTarget &target,
                   PhShadingMode shadingMode = PhShadingMode::Full,
                   const PhMatrix4f *overscan = nullptr,
                   bool standsAlone = false);

  // Everything drawn on top of the finished image: the grid and any other
  // Overlay-pass component, then the transform gizmo and the editor overlays.
  // Runs against the display target after tone mapping, sharing the scene's
  // depth buffer so overlays are still occluded by geometry. The size is the
  // view's, `pixelRatio` of the picture's pixels to one of its own.
  void renderOverlay(PhGpuCommandBuffer &commandBuffer,
                     PhCameraComponent3d &camera, PhScene3dRenderMode mode,
                     float viewportWidth, float viewportHeight,
                     float pixelRatio,
                     std::span<PhNode3d *const> selectedNodes = {});

  // Render all cameras that have a target texture into their textures.
  // Must be called outside any active render pass (it opens its own passes).
  void renderTargetTextures(PhGpuCommandBuffer &commandBuffer);

  // Render every panoramic camera in the scene into its target texture: six
  // views from where it stands, folded into the layout it was asked for. Opens
  // its own passes, so it must run outside any.
  void renderPanoramicCameras(PhGpuCommandBuffer &commandBuffer);
  // And every UV camera.
  void renderUvCameras(PhGpuCommandBuffer &commandBuffer);

  // Offscreen cameras: a camera with a target texture, a panoramic one, the
  // feeds asked of them (PhScene::beginRenderEpoch). The pass lights them with
  // the maps and environment of the runtime's mode -- they are part of the
  // show, not of the editor.
  void beginRenderEpoch() override;
  bool claimOffscreenFrame() override;
  bool hasOffscreenCameras() override;
  bool offscreenTargetsStale() override;
  void renderOffscreenCameras(PhGpuCommandBuffer &commandBuffer) override;
  // Cameras and projectors, at their resolution.
  std::vector<PhCameraFeedSource>
  feedCameras(const PhSceneObjectDirectory &directory) const override;

  // Draw every feed asked of this scene's cameras from outside it
  // (PhCameraFeed). Opens its own passes, so it must run outside any.
  void renderCameraFeeds(PhGpuCommandBuffer &commandBuffer);
  // The same pictures once more, drawn by `renderer` from what the scene is now
  // (PhSceneShots3d) and graded as ever; what a feed holds besides stays. Only
  // of 3D cameras with one eye: the others keep theirs. For one picture after
  // another that may take their time, once the scene's own are drawn and
  // submitted; under the GPU lock. What is not in them as it should be is added
  // to `leftOut`. False, with the reason in `error`, when one was not drawn.
  bool drawFeedsWith(PhShotRenderer &renderer, const PhShotQuality &quality,
                     PhSceneShots3d &shots, std::map<std::string, int> &leftOut,
                     std::string &error, const std::stop_token &stop = {});

  // What both eyes of `camera` see, laid into `target` through `eyes`, which
  // the caller keeps: graded as `chain` grades, without its effects. Opens its
  // own passes, so it must run outside any. `standsAlone` as in renderScene.
  bool renderStereo(PhGpuCommandBuffer &commandBuffer,
                    PhCameraComponent3d &camera, PhStereoPicture &eyes,
                    const PhPostProcessChain &chain, const PhColor &background,
                    PhGpuTexture &target, bool standsAlone = false);

  // What a UV camera makes of its subject, through `picture`, as above.
  bool renderUvPicture(PhGpuCommandBuffer &commandBuffer,
                       const PhUvCameraComponent3d &camera,
                       PhUvPicture &picture, const PhPostProcessChain &chain,
                       const PhColor &background, PhGpuTexture &target);

  // The same six views and fold, into a target the caller names -- for a
  // viewer that wants the picture without the camera having been given a
  // render texture to keep it in. `target` must be the HDR format the scene is
  // drawn in. Opens its own passes, so it must run outside any.
  bool renderPanoramicView(PhGpuCommandBuffer &commandBuffer,
                           PhPanoramicCameraComponent3d &camera,
                           PhGpuTexture &target);
  // With two eyes: a finished picture, as renderStereo makes.
  bool renderPanoramicStereo(PhGpuCommandBuffer &commandBuffer,
                             PhPanoramicCameraComponent3d &camera,
                             PhStereoPicture &eyes,
                             const PhPostProcessChain &chain,
                             PhGpuTexture &target);

  // Synchronously dispatch event through the scene node tree.
  // Phase 1: priority handlers (registered via addPriorityEventHandler) are
  // tried first in registration order. If one consumes the event (returns true)
  // dispatch stops and the result is true.
  // Phase 2: normal depth-first traversal of the root node tree.
  bool dispatchEvent(const PhEvent &event) override;

  // A pointer on a picture of the scene while it plays, to what it is over
  // (PhComponent3d::onPointerDown and the others). A move is told at the next
  // step.
  void pointer(const PhScenePointer &event) override;
  // The camera of the editor's view that gives the scene its input, and the
  // view's size in the pixels a pointer in it is said to be at.
  void setPointerView(PhCameraComponent3d *camera, float width, float height);

  // True when any component streams, so the runtime keeps rendering a scene
  // that is not running.
  bool hasLiveContent() const override;
  void updateContent() override;

  // The live picture this scene is drawn to lie over: the camera's own video,
  // for CG in it. With one, the scene takes a step for each of its frames, what
  // follows a tracker reads it at that frame's time, and every picture drawn
  // carries the frame it was drawn for (PhFrameStamp::plate), for a Plate layer
  // to show behind the CG. A media input, or a device with a picture.
  PhRef<PhResource> plate() const;
  void setPlate(PhRef<PhResource> plate);
  // Which of a device's sensors. Empty: the first with a picture.
  const std::string &plateSensor() const;
  void setPlateSensor(const std::string &name);
  std::string plateOptions() const;
  std::string plateSensorOptions() const;
  bool hasPlateDevice() const;
  // The frame this step is drawn for, and when it was taken. Null and 0 with no
  // plate, or before its first frame.
  std::shared_ptr<const PhVideoFrame> plateFrame() const;
  int64_t plateTimeNs() const;
  bool hasPlate() const;
  uint64_t plateFrameCount() const;

  // A device whose sensor steps the scene, for one with no plate: a step for
  // each sample, so what is drawn follows a tracker sample by sample rather
  // than beating against it (a FreeD head at field rate, a PTZ camera's
  // reports). The device is held open while the scene is. A plate, when there
  // is one, steps it instead.
  PhRef<PhSensorSourceResource> stepDevice() const;
  void setStepDevice(PhRef<PhSensorSourceResource> device);
  // Which of its sensors, as "Kind/Name". Empty: its first.
  const std::string &stepSensor() const;
  void setStepSensor(const std::string &sensor);
  std::string stepSensorOptions() const;
  bool hasStepDevice() const;
  bool hasStepSource() const override;
  uint64_t stepSourceCount() const override;

  bool saveToFile(const std::string &path) const override;
  PhArchive saveArchive() const override;
  std::optional<PhArchive> savePlayBaseline(
      std::unordered_map<std::string, PhVariant> &refs) const override;
  void restorePlayBaseline(
      const PhArchive &baseline,
      const std::unordered_map<std::string, PhVariant> &refs) override;
  bool loadFromFile(const std::string &path) override;

  // Register a component to receive events before the normal tree traversal.
  // Useful for editor-only components (gizmo) that need guaranteed priority.
  void addPriorityEventHandler(PhComponent3d *handler);
  void removePriorityEventHandler(PhComponent3d *handler);

  // The enabled components of active nodes that a ray in the world may hit --
  // all but the meshes it goes past -- in document order, those of one node
  // following each other. For what looks for the nearest: gone through one by
  // one, those of a large scene take longer than the few that are hit. With an
  // `eye` only what shows at its distance from there; with `onlyMeshes` no more
  // than the meshes, for what looks for a surface.
  std::vector<PhComponent3d *> alongRay(const PhVector3f &origin,
                                        const PhVector3f &direction,
                                        const PhVector3f *eye = nullptr,
                                        bool onlyMeshes = false) const;

  // The things within `distance` of a place in the world, nearest first. How
  // far a node is goes by the box round what is on it -- its mesh, copies,
  // points or solid; 0 within it -- and by its origin when it has none, unless
  // a mesh is under it: a group is where its things are, and is not found
  // itself.
  //
  // With a `tag`, what is found is what has it: a node with all that is under
  // it. Without, each node by itself, and the parts of a model or a prefab as
  // the node that it is on. `except` is left out, with all under it and what it
  // is a part of: who looks about does not find itself. Only what is active,
  // whether seen or not, and nothing that only the editor has.
  struct Nearby {
    PhNode3d *node = nullptr;
    float distance = 0.0f;
  };
  std::vector<Nearby> nearby(const PhVector3f &position, float distance,
                             const std::string &tag = {},
                             const PhNode3d *except = nullptr) const;
  std::vector<PhNode3d *> nodesNear(const PhVector3f &position, float distance,
                                    const std::string &tag = {},
                                    const PhNode3d *except = nullptr) const;
  // The first of those, or null; with a distance of 0 however far it is.
  PhNode3d *nearestNode(const PhVector3f &position, float distance = 0.0f,
                        const std::string &tag = {},
                        const PhNode3d *except = nullptr) const;

  // Pick a camera visualization or the nearest mesh node under a viewport
  // pixel (origin top-left, logical pixels matching the gizmo/event
  // convention). Camera overlays use their visible screen-space shape; meshes
  // use an AABB broad phase followed by triangle tests. Nodes carrying any bit
  // in `excludeFlags` are skipped. Returns null on empty space. Headless-safe.
  PhNode3d *pickNode(float screenX, float screenY,
                     const PhCameraComponent3d &camera, uint32_t viewportWidth,
                     uint32_t viewportHeight, uint32_t excludeFlags = 0);
  // Every node something pickNode() could hit lies in, within the screen
  // rectangle between two corners (a marquee; touching is enough), in
  // document order. Not depth-tested: what is hidden behind is taken too.
  std::vector<PhNode3d *>
  pickNodesInRect(const PhVector2f &corner0, const PhVector2f &corner1,
                  const PhCameraComponent3d &camera, uint32_t viewportWidth,
                  uint32_t viewportHeight, uint32_t excludeFlags = 0);
  // Where something put at a viewport pixel goes, in world space: on the
  // nearest mesh surface under it, else on the ground plane (y = 0) in front
  // of the camera, else `fallbackDistance` along the ray. Only solid geometry
  // counts as a surface -- not lines, camera or light overlays. Unlike
  // pickNode, a node carrying `excludeFlags` is skipped with everything under
  // it, so a thing being placed can be kept from landing on itself.
  PhVector3f placementPoint(float screenX, float screenY,
                            const PhCameraComponent3d &camera,
                            uint32_t viewportWidth, uint32_t viewportHeight,
                            float fallbackDistance, uint32_t excludeFlags = 0);
  // The nearest solid surface along a world-space ray, within `maxDistance`:
  // where it is, which way it faces (towards the ray's start) and whose it is.
  // `skip` and everything under it are left out -- a character feeling for
  // the ground must not find its own feet. Only solid geometry counts, as for
  // placementPoint. A null node when nothing is there.
  struct RayHit {
    PhNode3d *node = nullptr;
    PhVector3f point = PhVector3f::Zero();
    PhVector3f normal = PhVector3f::UnitY();
    PhVector2f uv = PhVector2f::Zero();
    float distance = 0.0f;
  };
  RayHit castRay(const PhVector3f &origin, const PhVector3f &direction,
                 float maxDistance, const PhNode3d *skip = nullptr);
  // What a material put at a viewport pixel lands on: the nearest solid mesh
  // surface under it, when its node has a MeshRendererComponent3d, and the
  // material slot that part of the mesh is drawn with. A null node when the
  // pixel shows no surface, or one nothing could put a material on. Nodes
  // carrying `excludeFlags` are skipped as by pickNode.
  struct MaterialSlotHit {
    PhNode3d *node = nullptr;
    uint32_t slot = 0;
  };
  MaterialSlotHit pickMaterialSlot(float screenX, float screenY,
                                   const PhCameraComponent3d &camera,
                                   uint32_t viewportWidth,
                                   uint32_t viewportHeight,
                                   uint32_t excludeFlags = 0);

  void removeNodeSafe(PhNode3d *node);
  void flushPendingDeletions() override;
  std::vector<PhObject *> collectObjects() const override;

  // Snapshot of the bodies belonging to `world` (see physicsWorlds).
  PhPhysicsSceneSnapshot
  buildPhysicsSnapshot(const PhPhysicsWorldComponent3d *world) const;
  // The scene default world's snapshot, for callers with a single world.
  PhPhysicsSceneSnapshot buildPhysicsSnapshot() const;
  void applyPhysicsWriteBack(const PhPhysicsWriteBack &writeBack);
  // Place a body's node at a world pose (converting through its parent). Used
  // by writeback and by the runtime's fixed-timestep interpolation.
  void setBodyWorldPose(const std::string &nodeId,
                        const PhTransformf &worldPose);
  // Apply a hierarchy of world poses parent-first. A single unordered physics
  // result can contain both an articulated parent and its children.
  void setBodyWorldPoses(
      std::vector<std::pair<std::string, PhTransformf>> worldPoses);

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneEvent(const PhEvent &event) override;

private:
  void renderNode(PhNode3d *node, const PhRender3dContext &context);
  void renderDepthNode(PhNode3d *node, const PhDepthRender3dContext &context);
  bool renderPanoramicViewLocked(PhGpuCommandBuffer &commandBuffer,
                                 PhPanoramicCameraComponent3d &camera,
                                 PhGpuTexture &target);
  bool renderPanoramicStereoLocked(PhGpuCommandBuffer &commandBuffer,
                                   PhPanoramicCameraComponent3d &camera,
                                   PhStereoPicture &eyes,
                                   const PhPostProcessChain &chain,
                                   PhGpuTexture &target);
  struct SceneView;
  void prepareLightMapsLocked(PhGpuCommandBuffer &commandBuffer,
                              PhScene3dRenderMode mode);
  void prepareEnvironmentLocked(PhScene3dRenderMode mode);
  // Has the Reflection Probes that are due look about them, in command buffers
  // of its own that are submitted when it returns.
  void lookAboutLocked(PhScene3dRenderMode mode);
  // The six views from `view`'s place into `faces`.
  void renderFacesLocked(PhGpuCommandBuffer &commandBuffer, SceneView view,
                         PhPanoramaRenderer &faces, const PhColor &background,
                         float nearPlane, float farPlane);
  // One of a camera's two eyes, and what goes by its pictures knows it by.
  struct SceneEye;
  void lookThroughLocked(SceneView &view, const PhCameraComponent3d &camera,
                         uint32_t width, uint32_t height,
                         const SceneEye *eye = nullptr);
  // What `draw` draws, after as many before it as it takes until what goes by
  // the pictures before has settled. Nothing in the scene moves for that.
  bool drawSettledLocked(const std::function<bool()> &draw);
  // The same for a picture that nobody drew the ones before of.
  bool drawAloneLocked(const std::function<bool()> &draw);
  bool renderSceneViewLocked(PhGpuCommandBuffer &commandBuffer,
                             const SceneView &view,
                             const PhScene3dTarget &target);

  // How the light-map baker draws this scene into a tile. Nested so it reaches
  // the traversal above; defined where the frame graph is.
  class DepthGeometry;

  void renderEditorItems(PhGpuCommandBuffer &commandBuffer,
                         PhCameraComponent3d &camera,
                         const PhMatrix4f &viewProjection,
                         const PhVector3f &cameraPosition, float viewportWidth,
                         float viewportHeight,
                         std::span<PhNode3d *const> selectedNodes);

  // Every enabled camera of the show with a target texture.
  std::vector<PhCameraComponent3d *> targetCameras() const;

  // One camera into one render texture: the lit scene, the post-process chain,
  // then the overlay pass. The camera keeps its own resolution; a texture of
  // another shape gets the middle of its frame (getViewProjectionMatrix with
  // an aspect). True once the texture holds the new picture. Called with
  // renderMutex held.
  bool renderCameraIntoLocked(PhGpuCommandBuffer &commandBuffer,
                              PhCameraComponent3d &camera,
                              PhRenderTextureResource &target,
                              bool withProjectors = true,
                              PhViewPasses *passes = nullptr,
                              const SceneEye *eye = nullptr);
  bool drawCameraWith(PhShotRenderer &renderer, const PhShotQuality &quality,
                      PhSceneShots3d &shots, const PhCameraComponent3d &camera,
                      PhRenderTextureResource &target,
                      std::map<std::string, int> &leftOut, std::string &error,
                      const std::stop_token &stop);
  bool finishTextureLocked(PhGpuCommandBuffer &commandBuffer,
                           PhRenderTextureResource &target);
  bool renderUvCameraIntoLocked(PhGpuCommandBuffer &commandBuffer,
                                const PhUvCameraComponent3d &camera,
                                PhRenderTextureResource &target);
  bool renderUvPictureLocked(PhGpuCommandBuffer &commandBuffer,
                             const PhUvCameraComponent3d &camera,
                             PhUvPicture &picture,
                             const PhPostProcessChain &chain,
                             const PhColor &background, PhGpuTexture &target);
  bool renderStereoLocked(PhGpuCommandBuffer &commandBuffer,
                          PhCameraComponent3d &camera, PhStereoPicture &eyes,
                          const PhPostProcessChain &chain,
                          const PhColor &background, PhGpuTexture &target,
                          bool withProjectors, PhViewPasses *passes);
};
