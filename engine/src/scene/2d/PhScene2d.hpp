#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysics2d.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"

#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhCameraComponent2d;
class PhComponent2d;
class PhGpuCommandBuffer;
class PhNode2d;
class PhPrimitiveBatch;

/**
 * @brief A free 2D scene: games, simulations, environments for learning
 *
 * World units, y up. What is seen is what a camera (PhCameraComponent2d) on a
 * node sees, or the editor's own view (viewCenter / viewScale), which is not
 * part of the scene. Playing restores what it changed when it stops, as a 3D
 * scene does.
 */
class PH_API PhScene2d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene2d();
  ~PhScene2d() override;

  PhScene2d(const PhScene2d &) = delete;
  PhScene2d &operator=(const PhScene2d &) = delete;

  PhNode2d *rootNode();
  const PhNode2d *rootNode() const;
  PhSceneNode *rootSceneNode() const override;
  void placeNewNode(PhSceneNode &parent, PhSceneNode &node) const override;
  PhNode2d *createNode(const std::string &name = "Node");
  PhNode2d *createNodeWithComponent(const std::string &componentTypeName,
                                    const std::string &name = "");
  PhNode2d *createNodeWithComponentProperties(
      const std::string &componentTypeName,
      const std::map<std::string, PhVariant> &properties,
      const std::string &name = "");

  std::vector<std::string> componentTypeNames() const;
  std::vector<PhVariant> componentTypeCatalog() const;
  std::map<std::string, PhVariant>
  describeComponentType(const std::string &typeName) const;

  // Every camera of an active node, in tree order.
  std::vector<PhCameraComponent2d *> cameras() const;

  // --- Drawing --------------------------------------------------------------

  // Every enabled drawable of every active node, in sorting order and then
  // tree order, inside an open render pass.
  void draw(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
            PhGpuTextureFormat colorFormat, PhGpuSampleCount sampleCount,
            bool editor) const;
  // The editor's lines: every component's gizmo, and an outline around what
  // is selected.
  void drawGizmos(PhPrimitiveBatch &batch, const PhMatrix4f &viewProjection,
                  float worldPerPixel,
                  std::span<PhNode2d *const> selected) const;

  // --- Pictures leaving the scene ------------------------------------------

  // The feeds other scenes ask of its cameras (PhCameraFeed), drawn once per
  // runtime step (PhScene::beginRenderEpoch).
  void beginRenderEpoch() override;
  bool claimOffscreenFrame() override;
  bool hasOffscreenCameras() override;
  bool offscreenTargetsStale() override;
  void renderOffscreenCameras(PhGpuCommandBuffer &commandBuffer) override;
  // The names of the nodes that show something, each once.
  std::vector<std::string> coverNames() const;
  // How much of each point of a camera's picture, as large as `into`, three of
  // them are seen at, from the `first` of coverNames() on: in its red, green
  // and blue. Outside of any pass.
  bool renderCovers(PhGpuCommandBuffer &cb, const PhCameraComponent2d &camera,
                    size_t first, PhGpuTexture &into) const;
  std::vector<PhCameraFeedSource>
  feedCameras(const PhSceneObjectDirectory &directory) const override;

  // --- The editor's view (not part of the scene) ---------------------------

  void setViewportSize(int width, int height);
  int viewportWidth() const;
  int viewportHeight() const;
  PhVector2f viewCenter() const;
  void setViewCenter(const PhVector2f &center);
  // Screen pixels per world unit.
  float viewScale() const;
  void setViewScale(float scale);
  PhMatrix4f editorViewProjection() const;
  // A point of the view (pixels, (0, 0) top-left) in the world.
  PhVector2f viewportToWorld(float x, float y) const;
  // Everything drawn, and the cameras' frames, in view; with nothing to show,
  // the origin at the default scale. What there is stays in view when the view
  // becomes another size (PhViewportResizeEvent), until it is moved or zoomed.
  void fitView(float coverage = 0.9f);
  bool isViewFitted() const;
  // What the view just holds while it is, in world units; (0, 0) otherwise.
  PhVector2f fittedSize() const;
  // The view a new scene opens with: the origin, this many pixels per unit.
  static constexpr float kDefaultViewScale = 100.0f;

  // --- Picking --------------------------------------------------------------

  // The front-most node something drawn covers at `world`, or null.
  PhNode2d *pickNode(const PhVector2f &world, uint32_t excludeFlags = 0) const;
  // Every node something drawn on touches the rectangle between the corners.
  std::vector<PhNode2d *> pickNodesInRect(const PhVector2f &corner0,
                                          const PhVector2f &corner1,
                                          uint32_t excludeFlags = 0) const;
  // What its components cover, in the world; empty for a node with nothing
  // drawn.
  static std::optional<PhRectf> worldBounds(const PhNode2d &node);

  // --- Physics --------------------------------------------------------------

  // The nearest collider from `origin` along `direction`, up to `distance`,
  // of those whose layer `mask` takes. Only while playing: the physics exists
  // then.
  PhPhysics2dRayHit raycast(const PhVector2f &origin,
                            const PhVector2f &direction, float distance,
                            uint32_t mask = 0xffffffffu) const;
  // Whether a backend is moving the bodies.
  bool isPhysicsRunning() const;

  // --- Pointer --------------------------------------------------------------

  // A pointer on a picture of the scene, while it plays: through a camera
  // (its picture's 0..1, cut to the picture's shape as the camera cuts it) or
  // the editor's view. Hit-tested as the editor picks (pickNode), and told to
  // the components of the node it hit (PhComponent2d::onPointer*).
  void pointer(const PhScenePointer &event) override;

  // --- Scene ----------------------------------------------------------------

  void updateContent() override;
  bool hasLiveContent() const override;
  bool saveToFile(const std::string &path) const override;
  PhArchive saveArchive() const override;
  bool loadFromFile(const std::string &path) override;
  std::optional<PhArchive> savePlayBaseline(
      std::unordered_map<std::string, PhVariant> &refs) const override;
  void restorePlayBaseline(
      const PhArchive &baseline,
      const std::unordered_map<std::string, PhVariant> &refs) override;

  // The editor's view events, through the tree; whether something took it.
  bool dispatchEvent(const PhEvent &event) override;

  void removeNodeSafe(PhNode2d *node);
  void flushPendingDeletions() override;
  std::vector<PhObject *> collectObjects() const override;

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneEvent(const PhEvent &event) override;
};
